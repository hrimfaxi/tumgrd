/* 主机侧测试用桩：db/reconcile/runner 只用到 tumgrd.h 里带的 ubus 类型，
 * 给空壳就能在开发机上编译；ubus_if.c 的策略层测试（test_ubus）用到这里的
 * 函数声明，实现见 tests/stub/fake_ubus.c。 */
#ifndef TUMGRD_TEST_LIBUBUS_H
#define TUMGRD_TEST_LIBUBUS_H

#include <stdint.h>

struct blob_attr;
struct blobmsg_policy;
struct ubus_object;
struct ubus_object_type;
struct ubus_method;

struct ubus_context {
  int dummy;
};

struct ubus_request_data {
  int dummy;
};

struct ubus_event_handler {
  void (*cb)(struct ubus_context *ctx, struct ubus_event_handler *ev, const char *type, struct blob_attr *msg);
  void *opaque;
};

struct uloop_timeout {
  void (*cb)(struct uloop_timeout *t);
  void *opaque;
};

enum ubus_msg_status {
  UBUS_STATUS_OK               = 0,
  UBUS_STATUS_INVALID_ARGUMENT = 4,
  UBUS_STATUS_NOT_FOUND        = 5,
  UBUS_STATUS_UNKNOWN_ERROR    = 9,
};

typedef int (*ubus_handler_t)(struct ubus_context *ctx, struct ubus_object *obj, struct ubus_request_data *req,
                              const char *method, struct blob_attr *msg);

struct ubus_method {
  const char                  *name;
  ubus_handler_t               handler;
  const struct blobmsg_policy *policy;
  int                          n_policy;
};

struct ubus_object_type {
  const char                   *name;
  const struct ubus_method     *methods;
  int                           n_methods;
};

struct ubus_object {
  const char                   *name;
  const struct ubus_object_type *type;
  const struct ubus_method     *methods;
  int                           n_methods;
  void                         *opaque;
};

#define UBUS_METHOD(_name, _handler, _policy)                                                                                  \
  {                                                                                                                            \
    .name = _name, .handler = _handler, .policy = _policy, .n_policy = ARRAY_SIZE(_policy)                                     \
  }
#define UBUS_METHOD_NOARG(_name, _handler)                                                                                     \
  {                                                                                                                            \
    .name = _name, .handler = _handler                                                                                         \
  }
#define UBUS_OBJECT_TYPE(_name, _methods)                                                                                      \
  {                                                                                                                            \
    .name = _name, .methods = _methods, .n_methods = ARRAY_SIZE(_methods)                                                      \
  }

struct ubus_context *ubus_connect(const char *path);
void                ubus_add_uloop(struct ubus_context *ctx);
int                 ubus_register_event_handler(struct ubus_context *ctx, struct ubus_event_handler *ev, const char *pattern);
int                 ubus_unregister_event_handler(struct ubus_context *ctx, struct ubus_event_handler *ev);
int                 ubus_add_object(struct ubus_context *ctx, struct ubus_object *obj);
int                 ubus_remove_object(struct ubus_context *ctx, struct ubus_object *obj);
void                ubus_free(struct ubus_context *ctx);
int                 ubus_send_reply(struct ubus_context *ctx, struct ubus_request_data *req, struct blob_attr *msg);

int  uloop_timeout_set(struct uloop_timeout *t, int msecs);
void uloop_timeout_cancel(struct uloop_timeout *t);

#endif
