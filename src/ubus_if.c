#include "ubus_if.h"
#include "helper.h"
#include "ipdetect.h"
#include "log.h"

#include "reconcile.h"
#include "register.h"
#include "runner.h"
#include "tumgrd.h"

#include <libubox/blobmsg_json.h>
#include <libubox/utils.h>

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int get_normalized_ip_version(struct blob_attr *attr, char *out, size_t out_len, const char *tag) {
  const char *raw = attr ? blobmsg_get_string(attr) : "";

  if (tumgrd_normalize_ip_version(raw, out, out_len) != 0) {
    log_error("[%s] invalid ip_version: %s", tag ? tag : "ubus", raw);
    return -1;
  }
  return 0;
}

#define TUMGRD_STARTUP_RECONCILE_DELAY_MS 3000

static void async_reconcile_start(struct tumgrd_ctx *ctx, bool force);

static bool blobmsg_get_bool_default(struct blob_attr *attr, bool defval) {
  if (!attr) {
    return defval;
  }
  return blobmsg_get_u8(attr) ? true : false;
}

static void reply_simple(struct ubus_context *ctx, struct ubus_request_data *req, const char *status, const char *message) {
  struct blob_buf b = {0};

  blob_buf_init(&b, 0);

  if (status) {
    blobmsg_add_string(&b, "status", status);
  }
  if (message) {
    blobmsg_add_string(&b, "message", message);
  }

  ubus_send_reply(ctx, req, b.head);
  blob_buf_free(&b);
}

static void add_node_brief(struct blob_buf *b, const struct tumgrd_node *n) {
  if (!b || !n) {
    return;
  }

  blobmsg_add_string(b, "uid", n->uid);
  blobmsg_add_string(b, "server_host", n->server_host);
  blobmsg_add_u32(b, "server_port", (uint32_t) n->server_port);
  blobmsg_add_string(b, "psk", n->psk);
  blobmsg_add_u32(b, "client_port", (uint32_t) n->client_port);

  if (n->description[0] != '\0') {
    blobmsg_add_string(b, "description", n->description);
  }
  if (n->client_comment[0] != '\0') {
    blobmsg_add_string(b, "client_comment", n->client_comment);
  }
  if (n->ip_check_url[0] != '\0') {
    blobmsg_add_string(b, "ip_check_url", n->ip_check_url);
  }
  blobmsg_add_string(b, "ip_version", n->ip_version);
  if (n->current_ip[0] != '\0') {
    blobmsg_add_string(b, "current_ip", n->current_ip);
  } else {
    blobmsg_add_string(b, "current_ip", "");
  }
  if (n->status[0] != '\0') {
    blobmsg_add_string(b, "node_status", n->status);
  } else {
    blobmsg_add_string(b, "node_status", "");
  }

  blobmsg_add_u64(b, "created_at", (uint64_t) n->created_at);
  blobmsg_add_u64(b, "last_updated", (uint64_t) n->last_updated);

  blobmsg_add_u32(b, "memlimit", n->has_memlimit ? (uint32_t) n->memlimit : 0);
  blobmsg_add_string(b, "xor", n->xor_key);

  blobmsg_add_u64(b, "lifetime", (uint64_t) n->lifetime);
  if (n->lifetime > 0 && n->last_applied_at > 1 && n->last_applied_at <= INT64_MAX - n->lifetime) {
    blobmsg_add_u64(b, "expires_at", (uint64_t) (n->last_applied_at + n->lifetime));
  }

  blobmsg_add_u32(b, "rotation_state", (uint32_t) n->rotation_state);
  if (n->rotation_state != TUMGRD_ROTATION_NONE && n->xor_key_pending[0]) {
    blobmsg_add_string(b, "xor_key_pending", n->xor_key_pending);
  }
}

/*
 * 按真实主键 (server_host, server_port, uid) 查找节点。
 *
 * 返回：
 *   0  成功
 *   1  未找到
 *  -1  数据库错误 / 参数错误
 */
static int resolve_node(struct tumgrd_db *db, const char *uid, const char *server_host, int server_port, const char *ip_version,
                        struct tumgrd_node *out) {
  int err;

  if (!db || !uid || !server_host || !ip_version || !out) {
    return -1;
  }

  err = tumgrd_db_get_node(db, server_host, server_port, uid, ip_version, out);
  if (err == 0) {
    return 0;
  }
  if (err == 1) {
    return 1;
  }

  return -1;
}

/* =========================================================================
 * 1. register
 * ========================================================================= */

enum {
  REG_UID,
  REG_SERVER_HOST,
  REG_SERVER_PORT,
  REG_CLIENT_PORT,
  REG_PSK,
  REG_DESCRIPTION,
  REG_CLIENT_COMMENT,
  REG_MEMLIMIT,
  REG_IP_CHECK_URL,
  REG_IP_VERSION,
  REG_XOR_KEY,
  REG_LIFETIME,
  __REG_MAX
};

static const struct blobmsg_policy reg_policy[__REG_MAX] = {
  [REG_UID]            = {.name = "uid", .type = BLOBMSG_TYPE_STRING},
  [REG_SERVER_HOST]    = {.name = "server_host", .type = BLOBMSG_TYPE_STRING},
  [REG_SERVER_PORT]    = {.name = "server_port", .type = BLOBMSG_TYPE_INT32},
  [REG_CLIENT_PORT]    = {.name = "client_port", .type = BLOBMSG_TYPE_INT32},
  [REG_PSK]            = {.name = "psk", .type = BLOBMSG_TYPE_STRING},
  [REG_DESCRIPTION]    = {.name = "description", .type = BLOBMSG_TYPE_STRING},
  [REG_CLIENT_COMMENT] = {.name = "client_comment", .type = BLOBMSG_TYPE_STRING},
  [REG_MEMLIMIT]       = {.name = "memlimit", .type = BLOBMSG_TYPE_INT32},
  [REG_IP_CHECK_URL]   = {.name = "ip_check_url", .type = BLOBMSG_TYPE_STRING},
  [REG_IP_VERSION]     = {.name = "ip_version", .type = BLOBMSG_TYPE_STRING},
  [REG_XOR_KEY]        = {.name = "xor", .type = BLOBMSG_TYPE_STRING},
  [REG_LIFETIME]       = {.name = "lifetime", .type = BLOBMSG_TYPE_INT32},
};

static int handle_register(struct ubus_context *ctx, struct ubus_object *obj, struct ubus_request_data *req, const char *method,
                           struct blob_attr *msg) {
  struct blob_attr              *tb[__REG_MAX];
  struct tumgrd_node             node;
  struct tumgrd_node             old_node;
  struct tumgrd_register_request r;
  int                            get_rc;
  int                            merge_rc;
  const char                    *action;
  int                            err;
  struct blob_buf                b            = {0};
  bool                           set_lifetime = false;
  bool                           have_old     = false;

  (void) method;
  struct tumgrd_ctx *tctx = container_of(obj, struct tumgrd_ctx, ubus_obj);

  memset(&node, 0, sizeof(node));
  memset(&old_node, 0, sizeof(old_node));
  memset(&r, 0, sizeof(r));

  blobmsg_parse(reg_policy, __REG_MAX, tb, blob_data(msg), blob_len(msg));

  if (!tb[REG_UID] || !tb[REG_SERVER_HOST] || !tb[REG_SERVER_PORT] || !tb[REG_CLIENT_PORT] || !tb[REG_PSK]) {
    return UBUS_STATUS_INVALID_ARGUMENT;
  }

  r.uid         = blobmsg_get_string(tb[REG_UID]);
  r.server_host = blobmsg_get_string(tb[REG_SERVER_HOST]);
  r.server_port = (int) blobmsg_get_u32(tb[REG_SERVER_PORT]);
  r.client_port = (int) blobmsg_get_u32(tb[REG_CLIENT_PORT]);
  r.psk         = blobmsg_get_string(tb[REG_PSK]);

  if (tb[REG_DESCRIPTION]) {
    r.description = blobmsg_get_string(tb[REG_DESCRIPTION]);
  }
  if (tb[REG_CLIENT_COMMENT]) {
    r.client_comment = blobmsg_get_string(tb[REG_CLIENT_COMMENT]);
  }
  if (tb[REG_MEMLIMIT]) {
    uint32_t memlimit = blobmsg_get_u32(tb[REG_MEMLIMIT]);

    /* ubus 给的是 u32：超出 int 范围的输入转成 int 会变负数，别让它被当成"清除上限" */
    if (memlimit > INT_MAX) {
      log_error("[register] memlimit out of range: %u", memlimit);
      return UBUS_STATUS_INVALID_ARGUMENT;
    }
    r.has_memlimit = true;
    r.memlimit     = (int) memlimit;
  }
  if (tb[REG_IP_CHECK_URL]) {
    r.ip_check_url = blobmsg_get_string(tb[REG_IP_CHECK_URL]);
  }
  if (tb[REG_XOR_KEY]) {
    r.xor_key = blobmsg_get_string(tb[REG_XOR_KEY]);
  }
  if (tb[REG_LIFETIME]) {
    r.has_lifetime = true;
    r.lifetime     = (int64_t) blobmsg_get_u32(tb[REG_LIFETIME]);
  }

  /* ip_version 是节点主键的一部分，先归一化才能去库里找旧节点 */
  char ip_version[16];
  if (get_normalized_ip_version(tb[REG_IP_VERSION], ip_version, sizeof(ip_version), "register") != 0) {
    return UBUS_STATUS_INVALID_ARGUMENT;
  }
  r.ip_version = ip_version;

  get_rc = tumgrd_db_get_node(&tctx->db, r.server_host, r.server_port, r.uid, ip_version, &old_node);
  if (get_rc == 0) {
    have_old = true;
  } else if (get_rc != 1) {
    return UBUS_STATUS_UNKNOWN_ERROR;
  }

  merge_rc = tumgrd_register_merge(&r, have_old ? &old_node : NULL, tctx->cfg.enable_xor, tctx->cfg.default_lifetime,
                                   (int64_t) time(NULL), &node, &set_lifetime);
  if (merge_rc == TUMGRD_REGISTER_INVALID) {
    return UBUS_STATUS_INVALID_ARGUMENT;
  }
  if (merge_rc != TUMGRD_REGISTER_OK) {
    return UBUS_STATUS_UNKNOWN_ERROR;
  }
  action = have_old ? "updated" : "created";

  err = tumgrd_db_upsert_node(&tctx->db, &node, set_lifetime);
  if (err != 0) {
    return UBUS_STATUS_UNKNOWN_ERROR;
  }

  /*
   * register 后立刻应用配置。
   * 失败时仍保留 DB 中的 desired state，方便后续自愈。
   */
  err = tumgrd_reconcile_one(&tctx->db, &tctx->cfg, &node, true, NULL);

  /* 无论 reconcile 成败，重新从 DB 读取最新状态（失败时 reconcile 会写 ERROR） */
  {
    struct tumgrd_node updated_node = {};

    int get_rc = tumgrd_db_get_node(&tctx->db, node.server_host, node.server_port, node.uid, node.ip_version, &updated_node);
    if (get_rc == 0) {
      node = updated_node;
    } else {
      log_warn("[register] failed to fetch node after reconcile: rc=%d", get_rc);
    }
  }

  blob_buf_init(&b, 0);
  blobmsg_add_string(&b, "status", err == 0 ? "ok" : "stored_but_apply_failed");
  blobmsg_add_string(&b, "action", action);
  blobmsg_add_u8(&b, "applied", err == 0 ? 1 : 0);
  add_node_brief(&b, &node);
  ubus_send_reply(ctx, req, b.head);
  blob_buf_free(&b);

  return UBUS_STATUS_OK;
}

/* =========================================================================
 * 2. deregister
 * ========================================================================= */

enum { DEREG_UID, DEREG_SERVER_HOST, DEREG_SERVER_PORT, DEREG_IP_VERSION, __DEREG_MAX };

static const struct blobmsg_policy dereg_policy[__DEREG_MAX] = {
  [DEREG_UID]         = {.name = "uid", .type = BLOBMSG_TYPE_STRING},
  [DEREG_SERVER_HOST] = {.name = "server_host", .type = BLOBMSG_TYPE_STRING},
  [DEREG_SERVER_PORT] = {.name = "server_port", .type = BLOBMSG_TYPE_INT32},
  [DEREG_IP_VERSION]  = {.name = "ip_version", .type = BLOBMSG_TYPE_STRING},
};

static int handle_deregister(struct ubus_context *ctx, struct ubus_object *obj, struct ubus_request_data *req,
                             const char *method, struct blob_attr *msg) {
  struct blob_attr  *tb[__DEREG_MAX];
  struct tumgrd_node node;
  int                resolve_rc;
  int                rc_server;
  int                rc_client;
  int                rc_db;
  struct blob_buf    b = {0};

  (void) method;

  struct tumgrd_ctx *tctx = container_of(obj, struct tumgrd_ctx, ubus_obj);

  blobmsg_parse(dereg_policy, __DEREG_MAX, tb, blob_data(msg), blob_len(msg));

  if (!tb[DEREG_UID] || !tb[DEREG_SERVER_HOST] || !tb[DEREG_SERVER_PORT]) {
    return UBUS_STATUS_INVALID_ARGUMENT;
  }

  char ip_version[16];
  if (get_normalized_ip_version(tb[DEREG_IP_VERSION], ip_version, sizeof(ip_version), "deregister") != 0) {
    return UBUS_STATUS_INVALID_ARGUMENT;
  }

  resolve_rc = resolve_node(&tctx->db, blobmsg_get_string(tb[DEREG_UID]), blobmsg_get_string(tb[DEREG_SERVER_HOST]),
                            (int) blobmsg_get_u32(tb[DEREG_SERVER_PORT]), ip_version, &node);

  if (resolve_rc == 1) {
    reply_simple(ctx, req, "not_found", "node not found");
    return UBUS_STATUS_OK;
  }

  if (resolve_rc != 0) {
    return UBUS_STATUS_UNKNOWN_ERROR;
  }

  rc_server = tumgrd_runner_server_del(&node);
  rc_client = tumgrd_runner_client_del(&node);
  rc_db     = tumgrd_db_delete_node(&tctx->db, node.server_host, node.server_port, node.uid, node.ip_version);

  blob_buf_init(&b, 0);

  if (rc_db != 0) {
    blobmsg_add_string(&b, "status", "error");
    blobmsg_add_string(&b, "message", "database delete failed");
  } else if (rc_server == 0 && rc_client == 0) {
    blobmsg_add_string(&b, "status", "deleted");
  } else {
    blobmsg_add_string(&b, "status", "deleted_with_cleanup_errors");
  }

  blobmsg_add_u8(&b, "server_deleted", rc_server == 0 ? 1 : 0);
  blobmsg_add_u8(&b, "client_deleted", rc_client == 0 ? 1 : 0);
  blobmsg_add_u8(&b, "db_deleted", rc_db == 0 ? 1 : 0);
  add_node_brief(&b, &node);

  ubus_send_reply(ctx, req, b.head);
  blob_buf_free(&b);

  return UBUS_STATUS_OK;
}

/* =========================================================================
 * 3. refresh
 * ========================================================================= */

enum { REF_UID, REF_SERVER_HOST, REF_SERVER_PORT, REF_IP_VERSION, REF_FORCE, REF_ALL, __REF_MAX };

static const struct blobmsg_policy ref_policy[__REF_MAX] = {
  [REF_UID]         = {.name = "uid", .type = BLOBMSG_TYPE_STRING},
  [REF_SERVER_HOST] = {.name = "server_host", .type = BLOBMSG_TYPE_STRING},
  [REF_SERVER_PORT] = {.name = "server_port", .type = BLOBMSG_TYPE_INT32},
  [REF_IP_VERSION]  = {.name = "ip_version", .type = BLOBMSG_TYPE_STRING},
  [REF_FORCE]       = {.name = "force", .type = BLOBMSG_TYPE_BOOL},
  [REF_ALL]         = {.name = "all", .type = BLOBMSG_TYPE_BOOL},
};

static int handle_refresh(struct ubus_context *ctx, struct ubus_object *obj, struct ubus_request_data *req, const char *method,
                          struct blob_attr *msg) {
  struct blob_attr *tb[__REF_MAX];
  bool              is_all;
  bool              is_force;
  struct blob_buf   b = {0};
  int               err;

  (void) method;

  struct tumgrd_ctx *tctx = container_of(obj, struct tumgrd_ctx, ubus_obj);

  blobmsg_parse(ref_policy, __REF_MAX, tb, blob_data(msg), blob_len(msg));

  is_all   = blobmsg_get_bool_default(tb[REF_ALL], false);
  is_force = blobmsg_get_bool_default(tb[REF_FORCE], false);

  blob_buf_init(&b, 0);

  if (is_all) {
    /* 改走异步分批轮：立即返回，调用方用 status 观察各节点结果，
     * 不再让一个卡住的隧道服务器把整个管理面冻住 */
    async_reconcile_start(tctx, is_force);

    blobmsg_add_string(&b, "status", "started");
    blobmsg_add_string(&b, "scope", "all");
    blobmsg_add_u8(&b, "force", is_force ? 1 : 0);

    ubus_send_reply(ctx, req, b.head);
    blob_buf_free(&b);
    return UBUS_STATUS_OK;
  }

  if (!tb[REF_UID] || !tb[REF_SERVER_HOST] || !tb[REF_SERVER_PORT]) {
    blob_buf_free(&b);
    return UBUS_STATUS_INVALID_ARGUMENT;
  }

  char ip_version[16];
  if (get_normalized_ip_version(tb[REF_IP_VERSION], ip_version, sizeof(ip_version), "refresh") != 0) {
    blob_buf_free(&b);
    return UBUS_STATUS_INVALID_ARGUMENT;
  }

  {
    struct tumgrd_node node;
    int                resolve_rc;

    resolve_rc = resolve_node(&tctx->db, blobmsg_get_string(tb[REF_UID]), blobmsg_get_string(tb[REF_SERVER_HOST]),
                              (int) blobmsg_get_u32(tb[REF_SERVER_PORT]), ip_version, &node);

    if (resolve_rc == 1) {
      blobmsg_add_string(&b, "status", "not_found");
      ubus_send_reply(ctx, req, b.head);
      blob_buf_free(&b);
      return UBUS_STATUS_OK;
    }

    if (resolve_rc != 0) {
      blob_buf_free(&b);
      return UBUS_STATUS_UNKNOWN_ERROR;
    }

    err = tumgrd_reconcile_one(&tctx->db, &tctx->cfg, &node, is_force, NULL);

    /* Re-fetch from DB: reconcile may have updated current_ip/status/rotation */
    {
      struct tumgrd_node updated_node = {};

      int get_rc = tumgrd_db_get_node(&tctx->db, node.server_host, node.server_port, node.uid, node.ip_version, &updated_node);
      if (get_rc == 0) {
        node = updated_node;
      } else {
        log_warn("[refresh] failed to fetch node after reconcile: rc=%d", get_rc);
      }
    }

    blobmsg_add_string(&b, "status", err == 0 ? "ok" : "error");
    blobmsg_add_string(&b, "scope", "one");
    blobmsg_add_u8(&b, "force", is_force ? 1 : 0);
    blobmsg_add_string(&b, "note", "force=true forces apply; otherwise apply only when IP changed or status error");
    add_node_brief(&b, &node);

    ubus_send_reply(ctx, req, b.head);
    blob_buf_free(&b);
    return UBUS_STATUS_OK;
  }
}

/* =========================================================================
 * 4. status / dump
 * ========================================================================= */

static int handle_status(struct ubus_context *ctx, struct ubus_object *obj, struct ubus_request_data *req, const char *method,
                         struct blob_attr *msg) {
  struct tumgrd_node *nodes = NULL;
  size_t              count = 0;
  size_t              i;
  int                 err;
  struct blob_buf     b = {0};
  void               *array;

  (void) method;
  (void) msg;

  struct tumgrd_ctx *tctx = container_of(obj, struct tumgrd_ctx, ubus_obj);

  err = tumgrd_db_list_nodes(&tctx->db, &nodes, &count);
  if (err != 0) {
    return UBUS_STATUS_UNKNOWN_ERROR;
  }

  blob_buf_init(&b, 0);
  blobmsg_add_string(&b, "status", "ok");
  blobmsg_add_u32(&b, "count", (uint32_t) count);

  array = blobmsg_open_array(&b, "nodes");
  for (i = 0; i < count; i++) {
    void *table = blobmsg_open_table(&b, NULL);
    add_node_brief(&b, &nodes[i]);
    blobmsg_close_table(&b, table);
  }
  blobmsg_close_array(&b, array);

  ubus_send_reply(ctx, req, b.head);
  blob_buf_free(&b);

  tumgrd_db_free_nodes(nodes);
  return UBUS_STATUS_OK;
}

/* =========================================================================
 * ubus object
 * ========================================================================= */

static const struct ubus_method tumgrd_methods[] = {
  UBUS_METHOD("register", handle_register, reg_policy),
  UBUS_METHOD("deregister", handle_deregister, dereg_policy),
  UBUS_METHOD("refresh", handle_refresh, ref_policy),
  UBUS_METHOD_NOARG("status", handle_status),
  UBUS_METHOD_NOARG("dump", handle_status),
};

static struct ubus_object_type tumgrd_obj_type = UBUS_OBJECT_TYPE("tumgrd", tumgrd_methods);

static void net_event_cb(struct ubus_context *ctx, struct ubus_event_handler *ev, const char *type, struct blob_attr *msg);

static void startup_reconcile_timer_cb(struct uloop_timeout *t);
static void periodic_reconcile_timer_cb(struct uloop_timeout *t);
static void wan_event_timer_cb(struct uloop_timeout *t);
static void reconcile_step_timer_cb(struct uloop_timeout *t);
static void async_reconcile_start(struct tumgrd_ctx *ctx, bool force);

int tumgrd_ubus_init(struct tumgrd_ctx *ctx) {
  int err;

  if (!ctx) {
    return -1;
  }

  ctx->ubus = ubus_connect(ctx->cfg.socket_path);
  if (!ctx->ubus) {
    log_error("ubus_connect failed: socket=%s", nonempty_or_default(ctx->cfg.socket_path, "(default)"));
    return -1;
  }
  ubus_add_uloop(ctx->ubus);

  ctx->net_event_registered = false;
  ctx->ubus_obj_added       = false;
  memset(&ctx->ubus_obj, 0, sizeof(ctx->ubus_obj));
  memset(&ctx->net_event_handler, 0, sizeof(ctx->net_event_handler));

  ctx->net_event_handler.cb = net_event_cb;
  err                       = ubus_register_event_handler(ctx->ubus, &ctx->net_event_handler, "network.interface");
  if (err != 0) {
    log_warn("ubus_register_event_handler failed: %d (will retry)", err);
  } else {
    ctx->net_event_registered = true;
  }

  ctx->ubus_obj.name      = "tumgrd";
  ctx->ubus_obj.type      = &tumgrd_obj_type;
  ctx->ubus_obj.methods   = tumgrd_methods;
  ctx->ubus_obj.n_methods = ARRAY_SIZE(tumgrd_methods);

  err = ubus_add_object(ctx->ubus, &ctx->ubus_obj);
  if (err != 0) {
    tumgrd_ubus_cleanup(ctx);
    return err;
  }
  ctx->ubus_obj_added = true;

  ctx->startup_reconcile_timer.cb = startup_reconcile_timer_cb;
  uloop_timeout_set(&ctx->startup_reconcile_timer, TUMGRD_STARTUP_RECONCILE_DELAY_MS);

  ctx->periodic_reconcile_timer.cb = periodic_reconcile_timer_cb;
  uloop_timeout_set(&ctx->periodic_reconcile_timer, ctx->cfg.interval_sec * 1000);

  ctx->wan_event_timer.cb = wan_event_timer_cb;

  ctx->reconcile_step_timer.cb = reconcile_step_timer_cb;

  return 0;
}

void tumgrd_ubus_cleanup(struct tumgrd_ctx *ctx) {
  if (!ctx || !ctx->ubus)
    return;

  if (ctx->net_event_registered) {
    ubus_unregister_event_handler(ctx->ubus, &ctx->net_event_handler);
    ctx->net_event_registered = false;
  }

  if (ctx->ubus_obj_added) {
    ubus_remove_object(ctx->ubus, &ctx->ubus_obj);
    ctx->ubus_obj_added = false;
  }

  uloop_timeout_cancel(&ctx->startup_reconcile_timer);
  uloop_timeout_cancel(&ctx->periodic_reconcile_timer);
  uloop_timeout_cancel(&ctx->wan_event_timer);
  uloop_timeout_cancel(&ctx->reconcile_step_timer);
  tumgrd_reconcile_round_free(&ctx->async_round);
  ctx->async_round_active = false;

  if (ctx->ubus) {
    ubus_free(ctx->ubus);
    ctx->ubus = NULL;
  }
}

static void net_event_cb(struct ubus_context *ctx, struct ubus_event_handler *ev, const char *type, struct blob_attr *msg) {
  (void) ctx;
  (void) type;

  if (!msg) {
    return;
  }

  struct tumgrd_ctx *tctx = container_of(ev, struct tumgrd_ctx, net_event_handler);

  /* ubus listen 看到的格式:
   * { "network.interface": {"action":"ifup","interface":"bird2"} }
   */
  struct blob_attr                  *tb[2];
  static const struct blobmsg_policy policy[] = {
    [0] = {"action", BLOBMSG_TYPE_STRING},
    [1] = {"interface", BLOBMSG_TYPE_STRING},
  };

  blobmsg_parse(policy, 2, tb, blob_data(msg), blob_len(msg));

  if (!tb[0] || !tb[1])
    return;

  const char *action = blobmsg_get_string(tb[0]);
  const char *ifname = blobmsg_get_string(tb[1]);

  log_debug("[ubus] network.interface %s %s", ifname, action);

  /* 只处理 ifup 事件，且接口匹配 */
  if (streq(action, "ifup") && check_wan_interface(ifname)) {
    log_info("[ubus] WAN interface %s up, scheduling forced reconcile", ifname);
    /* 正在跑的轮次里那份共享探测结果（round->probe）是 WAN 起来之前的地址，
     * 丢掉它，剩下的节点重新探测，不要拿旧地址去配置 */
    if (tctx->async_round_active) {
      memset(&tctx->async_round.probe, 0, sizeof(tctx->async_round.probe));
    }
    /* PPPoE 拨起来时 wan 和 wan6 两个逻辑接口会在几毫秒内各发一个 ifup，直接各跑一次
     * 就会把每条隧道的远端和本地配置拆建两遍。这里按固定窗口合并：重复 set 会把
     * uloop_timeout 往后推，最后只跑一次。 */
    uloop_timeout_set(&tctx->wan_event_timer, TUMGRD_WAN_EVENT_COALESCE_MS);
  }
}

/*
 * 后台 reconcile 分批跑：一轮里每个节点跑完就回到事件循环，ubus 请求（status、
 * register…）才能插进来。否则一个卡住的 helper（最坏 90s）会把整个管理面冻住，
 * 正好是出故障、最需要 tumgr status 的时候。
 */
static void async_reconcile_start(struct tumgrd_ctx *ctx, bool force) {
  if (ctx->async_round_active) {
    /* 已经有一轮在跑。强制请求（WAN ifup、启动）记下来，当前轮结束后补跑一轮；
     * 周期 tick（force=false）不排队：否则当一轮比 interval 还长时（WAN 不稳、每个
     * 节点都撞 deadline），每轮结束都会立刻开始下一轮，变成永不停歇地调外部工具。 */
    if (force) {
      ctx->async_round_again = true;
    }
    return;
  }

  if (tumgrd_reconcile_round_start(&ctx->db, &ctx->async_round, force) != 0) {
    return;
  }

  ctx->async_round_active = true;
  uloop_timeout_set(&ctx->reconcile_step_timer, 0);
}

static void reconcile_step_timer_cb(struct uloop_timeout *t) {
  struct tumgrd_ctx *ctx = container_of(t, struct tumgrd_ctx, reconcile_step_timer);

  if (tumgrd_reconcile_round_step(&ctx->db, &ctx->cfg, &ctx->async_round) > 0) {
    /* 还有节点：让出事件循环，下一次 uloop 再跑下一个。
     * 这里不能用 0：libubox 的 uloop_process_timeouts() 在一个循环里把所有已到期
     * 的定时器连着跑完（时间只在进循环时取一次，比较精度是毫秒），0 毫秒的定时器
     * 会立刻在同一批里再次到期，等于没让出；1 毫秒才保证先回到 fd 事件那一轮。 */
    uloop_timeout_set(t, 1);
    return;
  }

  if (ctx->async_round.failed != 0) {
    log_error("[reconcile] reconcile_all done with failures=%d", ctx->async_round.failed);
  } else {
    log_info("[reconcile] reconcile_all done");
  }

  tumgrd_reconcile_round_free(&ctx->async_round);
  ctx->async_round_active = false;

  /* 一轮跑完重新给周期定时器计时。周期 tick 有可能在某个阻塞的 helper 期间就已经
   * 到期，只是回调一直没机会执行：不重排的话它会在轮次结束的瞬间立刻开始下一轮，
   * 恢复间隔就没了（单节点、helper 每次都撞 deadline 时最明显）。uloop_timeout_set
   * 会先取消已挂起的定时器，所以这里也顺带把那个过期的 tick 吃掉。 */
  uloop_timeout_set(&ctx->periodic_reconcile_timer, ctx->cfg.interval_sec * 1000);

  if (ctx->async_round_again) {
    ctx->async_round_again = false;
    async_reconcile_start(ctx, true);
  }
}

static void startup_reconcile_timer_cb(struct uloop_timeout *t) {
  struct tumgrd_ctx *ctx = container_of(t, struct tumgrd_ctx, startup_reconcile_timer);

  async_reconcile_start(ctx, true);
}

static void wan_event_timer_cb(struct uloop_timeout *t) {
  struct tumgrd_ctx *ctx = container_of(t, struct tumgrd_ctx, wan_event_timer);

  async_reconcile_start(ctx, true);
}

static void ensure_net_event_registered(struct tumgrd_ctx *ctx) {
  if (ctx->net_event_registered || !ctx->ubus) {
    return;
  }
  if (ubus_register_event_handler(ctx->ubus, &ctx->net_event_handler, "network.interface") == 0) {
    ctx->net_event_registered = true;
    log_info("[ubus] registered network.interface event handler");
  }
}

static void periodic_reconcile_timer_cb(struct uloop_timeout *t) {
  struct tumgrd_ctx *ctx = container_of(t, struct tumgrd_ctx, periodic_reconcile_timer);

  ensure_net_event_registered(ctx);
  async_reconcile_start(ctx, false);
  uloop_timeout_set(&ctx->periodic_reconcile_timer, ctx->cfg.interval_sec * 1000);
}

// vim: set sw=2 ts=2 et:
