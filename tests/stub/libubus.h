/* 主机侧测试用桩：src/tumgrd.h 会带进 ubus/uloop 的类型，但 db/reconcile/runner
 * 都不碰它们，所以给一个空壳就能在开发机上编译。ubus_if.c 不能这样测。 */
#ifndef TUMGRD_TEST_LIBUBUS_H
#define TUMGRD_TEST_LIBUBUS_H

struct ubus_context;
struct ubus_object {
  void *opaque;
};
struct ubus_event_handler {
  void *opaque;
};
struct uloop_timeout {
  void *opaque;
};

#endif
