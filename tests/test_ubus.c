/* ubus_if.c 策略层的主机侧测试：register/deregister/refresh/status 的必填字段校验、
 * 回复状态映射、ip_version 归一化和 DB 落盘。
 *
 * ubus_if.c 依赖 libubus/libubox，主机上没有；tests/stub 提供最小 blobmsg + ubus 桩
 * （实现见 stub/fake_ubus.c），这里通过 tumgrd_ubus_init 之后挂在 ctx.ubus_obj 上的
 * 方法表直接调 handler。默认 IP 探测 URL 由 tests/CMakeLists.txt 指到没人监听的本机
 * 端口，所以 register/refresh 的探测一定失败 —— 正好覆盖"入库但应用失败"的分支。 */
#include "db.h"
#include "fake_ubus.h"
#include "helper.h"
#include "log.h"
#include "runner.h"
#include "tumgrd.h"
#include "ubus_if.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HOST  "1.2.3.4"
#define SPORT 14801

static int    failures;
static char   g_dir[256] = "/tmp/tumgrd-test-ubus-XXXXXX";
static char   g_log[512];

#define CHECK(cond)                                                                                                            \
  do {                                                                                                                         \
    if (!(cond)) {                                                                                                             \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                                 \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

static int write_exec(const char *path, const char *content) {
  FILE *f = fopen(path, "w");

  if (!f) {
    perror(path);
    return -1;
  }
  fputs(content, f);
  fclose(f);
  chmod(path, 0755);

  return 0;
}

static void remove_dir(const char *path) {
  DIR           *dir = opendir(path);
  struct dirent *ent;

  if (!dir) {
    return;
  }
  while ((ent = readdir(dir)) != NULL) {
    char victim[512];

    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
      continue;
    }
    snprintf(victim, sizeof(victim), "%s/%s", path, ent->d_name);
    unlink(victim);
  }
  closedir(dir);
  rmdir(path);
}

static int call_method(struct tumgrd_ctx *ctx, const char *name, struct blob_attr *msg) {
  struct ubus_request_data req = {0};
  int                     i;

  fake_ubus_reset_reply();
  for (i = 0; i < ctx->ubus_obj.n_methods; i++) {
    const struct ubus_method *m = &ctx->ubus_obj.methods[i];

    if (strcmp(m->name, name) == 0) {
      return m->handler(ctx->ubus, &ctx->ubus_obj, &req, name, msg);
    }
  }
  printf("  FAIL: method %s is not registered\n", name);
  failures++;

  return -1;
}

static void msg_key(struct blob_buf *b, const char *uid, const char *ip_version) {
  blob_buf_init(b, 0);
  blobmsg_add_string(b, "uid", uid);
  blobmsg_add_string(b, "server_host", HOST);
  blobmsg_add_u32(b, "server_port", SPORT);
  if (ip_version) {
    blobmsg_add_string(b, "ip_version", ip_version);
  }
}

/* 回复里的字符串字段比较：字段缺失也算失败 */
static int reply_status_is(const char *want) {
  const char *got = fake_reply_string("status");

  return got && strcmp(got, want) == 0;
}

int main(void) {
  struct tumgrd_ctx    ctx;
  struct tumgrd_node   node;
  struct blob_buf      m;
  char                 dbpath[512];
  char                 tool[512];
  char                 path_env[4096];
  const char          *old_path;
  bool                 db_opened = false;
  bool                 ctx_up    = false;

  log_verbosity = -1;
  tumgrd_runner_install_watchdog();

  if (!mkdtemp(g_dir)) {
    perror("mkdtemp");
    return 1;
  }
  snprintf(dbpath, sizeof(dbpath), "%s/nodes.db", g_dir);
  snprintf(g_log, sizeof(g_log), "%s/calls.log", g_dir);

  /* 假工具：deregister 要调 tuctl_client/ktuctl 删远端和本地客户端，都要成功 */
  snprintf(tool, sizeof(tool), "%s/tuctl_client", g_dir);
  if (write_exec(tool, "#!/bin/sh\n"
                       "cat >> \"$TUMGRD_TEST_LOG\"\n"
                       "printf 'server deleted:\\n'\n") != 0) {
    printf("  FAIL: cannot write the fake tuctl_client\n");
    failures++;
    return 1;
  }
  snprintf(tool, sizeof(tool), "%s/ktuctl", g_dir);
  if (write_exec(tool, "#!/bin/sh\n"
                       "echo \"ktuctl $*\" >> \"$TUMGRD_TEST_LOG\"\n") != 0) {
    printf("  FAIL: cannot write the fake ktuctl\n");
    failures++;
    return 1;
  }
  old_path = getenv("PATH");
  snprintf(path_env, sizeof(path_env), "%s:%s", g_dir, old_path ? old_path : "/usr/bin:/bin");
  setenv("PATH", path_env, 1);
  setenv("TUMGRD_TEST_LOG", g_log, 1);

  memset(&ctx, 0, sizeof(ctx));
  ctx.cfg.db_path          = dbpath;
  ctx.cfg.socket_path      = NULL;
  ctx.cfg.log_level        = "error";
  ctx.cfg.interval_sec     = 60;
  ctx.cfg.enable_xor       = false;
  ctx.cfg.use_client_ip    = false;
  ctx.cfg.fwmark           = TUMGRD_IPDETECT_FWMARK;
  ctx.cfg.default_lifetime = 0;

  if (tumgrd_db_open(&ctx.db, dbpath) != 0) {
    printf("  FAIL: cannot open the test db\n");
    failures++;
    goto out;
  }
  db_opened = true;
  if (tumgrd_db_init_schema(&ctx.db) != 0) {
    printf("  FAIL: cannot create the schema\n");
    failures++;
    goto out;
  }
  if (tumgrd_ubus_init(&ctx) != 0) {
    printf("  FAIL: tumgrd_ubus_init failed\n");
    failures++;
    goto out;
  }
  ctx_up = true;

  printf("ubus: status on an empty db\n");
  blob_buf_init(&m, 0);
  CHECK(call_method(&ctx, "status", m.head) == UBUS_STATUS_OK);
  CHECK(reply_status_is("ok"));
  CHECK(fake_reply_u64("count") == 0);
  CHECK(fake_reply_field("nodes") != NULL);
  blob_buf_free(&m);

  printf("ubus: register rejects missing fields and bad ip_version\n");
  blob_buf_init(&m, 0);
  blobmsg_add_string(&m, "uid", "u1");
  blobmsg_add_string(&m, "server_host", HOST);
  blobmsg_add_u32(&m, "server_port", SPORT);
  blobmsg_add_u32(&m, "client_port", 1443);
  CHECK(call_method(&ctx, "register", m.head) == UBUS_STATUS_INVALID_ARGUMENT); /* 缺 psk */
  CHECK(fake_reply_field("status") == NULL);
  blob_buf_free(&m);

  msg_key(&m, "u1", "ipv5");
  blobmsg_add_u32(&m, "client_port", 1443);
  blobmsg_add_string(&m, "psk", "psk-1");
  CHECK(call_method(&ctx, "register", m.head) == UBUS_STATUS_INVALID_ARGUMENT);
  blob_buf_free(&m);

  memset(&node, 0, sizeof(node));
  CHECK(tumgrd_db_get_node(&ctx.db, HOST, SPORT, "u1", "ipv4", &node) == 1);

  printf("ubus: register stores desired state when apply fails\n");
  msg_key(&m, "u1", "ipv4");
  blobmsg_add_u32(&m, "client_port", 1443);
  blobmsg_add_string(&m, "psk", "psk-1");
  CHECK(call_method(&ctx, "register", m.head) == UBUS_STATUS_OK);
  CHECK(reply_status_is("stored_but_apply_failed"));
  CHECK(fake_reply_string("action") && strcmp(fake_reply_string("action"), "created") == 0);
  CHECK(!fake_reply_bool("applied"));
  CHECK(fake_reply_string("uid") && strcmp(fake_reply_string("uid"), "u1") == 0);
  blob_buf_free(&m);

  memset(&node, 0, sizeof(node));
  CHECK(tumgrd_db_get_node(&ctx.db, HOST, SPORT, "u1", "ipv4", &node) == 0);
  CHECK(strcmp(node.psk, "psk-1") == 0);
  CHECK(strcmp(node.status, TUMGRD_STATUS_ERROR) == 0);

  printf("ubus: register again updates the existing node\n");
  msg_key(&m, "u1", "ipv4");
  blobmsg_add_u32(&m, "client_port", 1443);
  blobmsg_add_string(&m, "psk", "psk-2");
  CHECK(call_method(&ctx, "register", m.head) == UBUS_STATUS_OK);
  CHECK(fake_reply_string("action") && strcmp(fake_reply_string("action"), "updated") == 0);
  blob_buf_free(&m);
  memset(&node, 0, sizeof(node));
  CHECK(tumgrd_db_get_node(&ctx.db, HOST, SPORT, "u1", "ipv4", &node) == 0);
  CHECK(strcmp(node.psk, "psk-2") == 0);

  printf("ubus: register normalises the ip_version alias\n");
  msg_key(&m, "u2", "4");
  blobmsg_add_u32(&m, "client_port", 1444);
  blobmsg_add_string(&m, "psk", "psk-u2");
  CHECK(call_method(&ctx, "register", m.head) == UBUS_STATUS_OK);
  CHECK(fake_reply_string("ip_version") && strcmp(fake_reply_string("ip_version"), "ipv4") == 0);
  blob_buf_free(&m);
  memset(&node, 0, sizeof(node));
  CHECK(tumgrd_db_get_node(&ctx.db, HOST, SPORT, "u2", "ipv4", &node) == 0);

  printf("ubus: deregister validates fields and reports not_found\n");
  blob_buf_init(&m, 0);
  blobmsg_add_string(&m, "uid", "u1");
  blobmsg_add_string(&m, "server_host", HOST);
  CHECK(call_method(&ctx, "deregister", m.head) == UBUS_STATUS_INVALID_ARGUMENT); /* 缺 server_port */
  blob_buf_free(&m);

  msg_key(&m, "ghost", "ipv4");
  CHECK(call_method(&ctx, "deregister", m.head) == UBUS_STATUS_OK);
  CHECK(reply_status_is("not_found"));
  blob_buf_free(&m);

  printf("ubus: deregister deletes the row and reports success\n");
  msg_key(&m, "u1", "ipv4");
  CHECK(call_method(&ctx, "deregister", m.head) == UBUS_STATUS_OK);
  CHECK(reply_status_is("deleted"));
  CHECK(fake_reply_bool("server_deleted"));
  CHECK(fake_reply_bool("client_deleted"));
  CHECK(fake_reply_bool("db_deleted"));
  blob_buf_free(&m);
  memset(&node, 0, sizeof(node));
  CHECK(tumgrd_db_get_node(&ctx.db, HOST, SPORT, "u1", "ipv4", &node) == 1);

  printf("ubus: auto node (no ip_version) can be deregistered without one\n");
  msg_key(&m, "u3", NULL);
  blobmsg_add_u32(&m, "client_port", 1445);
  blobmsg_add_string(&m, "psk", "psk-u3");
  CHECK(call_method(&ctx, "register", m.head) == UBUS_STATUS_OK);
  blob_buf_free(&m);
  msg_key(&m, "u3", NULL);
  CHECK(call_method(&ctx, "deregister", m.head) == UBUS_STATUS_OK);
  CHECK(reply_status_is("deleted"));
  blob_buf_free(&m);

  printf("ubus: refresh validates scope and reports per-node failures\n");
  blob_buf_init(&m, 0);
  CHECK(call_method(&ctx, "refresh", m.head) == UBUS_STATUS_INVALID_ARGUMENT);
  blob_buf_free(&m);

  msg_key(&m, "ghost", "ipv4");
  CHECK(call_method(&ctx, "refresh", m.head) == UBUS_STATUS_OK);
  CHECK(reply_status_is("not_found"));
  blob_buf_free(&m);

  blob_buf_init(&m, 0);
  blobmsg_add_u8(&m, "all", 1);
  CHECK(call_method(&ctx, "refresh", m.head) == UBUS_STATUS_OK);
  CHECK(reply_status_is("started")); /* 异步轮，立即返回 */
  CHECK(fake_reply_string("scope") && strcmp(fake_reply_string("scope"), "all") == 0);
  CHECK(!fake_reply_bool("force"));
  blob_buf_free(&m);
  /* 清掉异步轮，避免影响后续用例 */
  tumgrd_reconcile_round_free(&ctx.async_round);
  ctx.async_round_active = false;

  msg_key(&m, "u2", "ipv4");
  blobmsg_add_u8(&m, "force", 1);
  CHECK(call_method(&ctx, "refresh", m.head) == UBUS_STATUS_OK);
  CHECK(reply_status_is("error"));
  CHECK(fake_reply_string("scope") && strcmp(fake_reply_string("scope"), "one") == 0);
  CHECK(fake_reply_bool("force"));
  CHECK(fake_reply_string("uid") && strcmp(fake_reply_string("uid"), "u2") == 0);
  blob_buf_free(&m);

out:
  if (ctx_up) {
    tumgrd_ubus_cleanup(&ctx);
  }
  if (db_opened) {
    tumgrd_db_close(&ctx.db);
  }
  remove_dir(g_dir);

  printf("%s (%d failure(s))\n", failures ? "FAILED" : "ok", failures);
  return failures ? 1 : 0;
}
