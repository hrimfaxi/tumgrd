/* 最小 blobmsg + ubus + uloop 桩实现：让 ubus_if.c 能在主机上编译并被策略层测试
 * 直接调用。只实现 ubus_if.c 用到的那部分语义，不是 libubox 的替代品。 */
#include "fake_ubus.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ blob */

static struct blob_attr *attr_new(struct blob_buf *buf, const char *name, int type) {
  struct blob_attr *a = calloc(1, sizeof(*a));

  if (!a) {
    return NULL;
  }
  a->name = name;
  a->type = type;
  *buf->tail = a;
  buf->tail = &a->next;

  return a;
}

/* own_strings: 克隆出来的树里 s 是 strdup 的；构造请求的节点里 s 是借来的 */
static void attr_free_list(struct blob_attr *a, bool own_strings) {
  while (a) {
    struct blob_attr *next = a->next;

    attr_free_list(a->child, own_strings);
    if (own_strings) {
      free((void *) a->s);
    }
    free(a);
    a = next;
  }
}

void blob_buf_init(struct blob_buf *buf, int id) {
  (void) id;
  memset(buf, 0, sizeof(*buf));
  buf->head = &buf->root;
  buf->tail = &buf->root.child;
}

void blob_buf_free(struct blob_buf *buf) {
  if (!buf->head) {
    return;
  }
  attr_free_list(buf->root.child, false);
  blob_buf_init(buf, 0);
}

int blobmsg_add_string(struct blob_buf *buf, const char *name, const char *string) {
  struct blob_attr *a = attr_new(buf, name, BLOBMSG_TYPE_STRING);

  if (!a) {
    return -1;
  }
  a->s = string ? string : "";

  return 0;
}

int blobmsg_add_u32(struct blob_buf *buf, const char *name, uint32_t val) {
  struct blob_attr *a = attr_new(buf, name, BLOBMSG_TYPE_INT32);

  if (!a) {
    return -1;
  }
  a->u = val;

  return 0;
}

int blobmsg_add_u64(struct blob_buf *buf, const char *name, uint64_t val) {
  struct blob_attr *a = attr_new(buf, name, BLOBMSG_TYPE_INT64);

  if (!a) {
    return -1;
  }
  a->u = val;

  return 0;
}

int blobmsg_add_u8(struct blob_buf *buf, const char *name, uint8_t val) {
  struct blob_attr *a = attr_new(buf, name, BLOBMSG_TYPE_INT8);

  if (!a) {
    return -1;
  }
  a->u = val;

  return 0;
}

static void *open_container(struct blob_buf *buf, const char *name, int type) {
  struct blob_attr *a = attr_new(buf, name, type);

  if (!a) {
    return NULL;
  }
  if (buf->depth < (int) (sizeof(buf->stack) / sizeof(buf->stack[0]))) {
    buf->stack[buf->depth++] = buf->tail;
  }
  buf->tail = &a->child;

  return a;
}

static void close_container(struct blob_buf *buf, void *cookie) {
  (void) cookie;
  if (buf->depth > 0) {
    buf->tail = buf->stack[--buf->depth];
  }
}

void *blobmsg_open_array(struct blob_buf *buf, const char *name) {
  return open_container(buf, name, BLOBMSG_TYPE_ARRAY);
}

void blobmsg_close_array(struct blob_buf *buf, void *cookie) {
  close_container(buf, cookie);
}

void *blobmsg_open_table(struct blob_buf *buf, const char *name) {
  return open_container(buf, name, BLOBMSG_TYPE_TABLE);
}

void blobmsg_close_table(struct blob_buf *buf, void *cookie) {
  close_container(buf, cookie);
}

void *blob_data(const struct blob_attr *attr) {
  return attr ? (void *) attr->child : NULL;
}

int blob_len(const struct blob_attr *attr) {
  (void) attr;
  return 0;
}

int blobmsg_parse(const struct blobmsg_policy *policy, int policy_len, struct blob_attr **tb, void *data, int len) {
  const struct blob_attr *attr;
  int                     i;

  (void) len;

  memset(tb, 0, sizeof(*tb) * (size_t) policy_len);

  for (attr = data; attr; attr = attr->next) {
    if (!attr->name) {
      continue;
    }
    for (i = 0; i < policy_len; i++) {
      if (!policy[i].name || strcmp(policy[i].name, attr->name) != 0) {
        continue;
      }
      /* 与 libubox 一致：类型对不上就当这个字段不存在 */
      if (policy[i].type != BLOBMSG_TYPE_UNSPEC && attr->type != policy[i].type) {
        continue;
      }
      tb[i] = (struct blob_attr *) attr;
      break;
    }
  }

  return 0;
}

const char *blobmsg_get_string(const struct blob_attr *attr) {
  return attr && attr->s ? attr->s : "";
}

uint32_t blobmsg_get_u32(const struct blob_attr *attr) {
  return attr ? (uint32_t) attr->u : 0;
}

uint8_t blobmsg_get_u8(const struct blob_attr *attr) {
  return attr ? (uint8_t) attr->u : 0;
}

/* ------------------------------------------------------------- ubus/uloop */

static struct ubus_context g_ubus_ctx;

struct ubus_context *ubus_connect(const char *path) {
  (void) path;
  return &g_ubus_ctx;
}

void ubus_add_uloop(struct ubus_context *ctx) {
  (void) ctx;
}

int ubus_register_event_handler(struct ubus_context *ctx, struct ubus_event_handler *ev, const char *pattern) {
  (void) ctx;
  (void) ev;
  (void) pattern;
  return 0;
}

int ubus_unregister_event_handler(struct ubus_context *ctx, struct ubus_event_handler *ev) {
  (void) ctx;
  (void) ev;
  return 0;
}

int ubus_add_object(struct ubus_context *ctx, struct ubus_object *obj) {
  (void) ctx;
  (void) obj;
  return 0;
}

int ubus_remove_object(struct ubus_context *ctx, struct ubus_object *obj) {
  (void) ctx;
  (void) obj;
  return 0;
}

void ubus_free(struct ubus_context *ctx) {
  (void) ctx;
}

int uloop_timeout_set(struct uloop_timeout *t, int msecs) {
  (void) t;
  (void) msecs;
  return 0;
}

void uloop_timeout_cancel(struct uloop_timeout *t) {
  (void) t;
}

/* 回复快照：真实 ubus_send_reply 会立刻把 blob 序列化走，而 handler 随后
 * blob_buf_free() 会释放节点，所以这里必须深拷贝一份留给测试断言。 */
static struct blob_attr *g_reply;

static struct blob_attr *clone_attr_list(const struct blob_attr *a) {
  struct blob_attr  *head = NULL;
  struct blob_attr **tail = &head;

  for (; a; a = a->next) {
    struct blob_attr *c = calloc(1, sizeof(*c));

    if (!c) {
      break;
    }
    c->name  = a->name;
    c->type  = a->type;
    c->u     = a->u;
    c->s     = a->s ? strdup(a->s) : NULL;
    c->child = clone_attr_list(a->child);
    *tail    = c;
    tail     = &c->next;
  }

  return head;
}

int ubus_send_reply(struct ubus_context *ctx, struct ubus_request_data *req, struct blob_attr *msg) {
  (void) ctx;
  (void) req;

  attr_free_list(g_reply, true);
  g_reply = clone_attr_list(msg ? msg->child : NULL);

  return 0;
}

void fake_ubus_reset_reply(void) {
  attr_free_list(g_reply, true);
  g_reply = NULL;
}

const struct blob_attr *fake_reply_field(const char *name) {
  const struct blob_attr *a;

  for (a = g_reply; a; a = a->next) {
    if (a->name && strcmp(a->name, name) == 0) {
      return a;
    }
  }

  return NULL;
}

const char *fake_reply_string(const char *name) {
  const struct blob_attr *a = fake_reply_field(name);

  return a && a->s ? a->s : NULL;
}

bool fake_reply_bool(const char *name) {
  const struct blob_attr *a = fake_reply_field(name);

  return a ? a->u != 0 : false;
}

uint64_t fake_reply_u64(const char *name) {
  const struct blob_attr *a = fake_reply_field(name);

  return a ? a->u : 0;
}
