#ifndef TUMGRD_H
#define TUMGRD_H

#include "db.h"
#include "reconcile.h"

#include <libubus.h>
#include <stdbool.h>

struct tumgrd_ctx {
  struct tumgrd_db          db;
  struct tumgrd_config      cfg;
  struct ubus_context      *ubus;
  struct ubus_object        ubus_obj;
  struct ubus_event_handler net_event_handler;
  struct uloop_timeout      startup_reconcile_timer;
  struct uloop_timeout      periodic_reconcile_timer;
  struct uloop_timeout      wan_event_timer;
  struct uloop_timeout      reconcile_step_timer;
  /* 后台 reconcile 的分批进度：一个事件循环只跑一个节点 */
  struct tumgrd_reconcile_round async_round;
  bool                          async_round_active;
  bool                          async_round_again;
  bool                          net_event_registered;
  bool                          ubus_obj_added;
};

#define TUMGRD_DB_PATH "/lib/tumgrd/tumgrd.db"
#ifndef TUMGRD_DEFAULT_IP_CHECK_URL
#define TUMGRD_DEFAULT_IP_CHECK_URL "http://ip.3322.net/"
#endif
#define TUMGRD_DEFAULT_IP_CHECK_HOST "ip.3322.net"
#define TUMGRD_DEFAULT_IP_CHECK_PATH "/"
#define TUMGRD_DEFAULT_IP_CHECK_PORT 80

#define TUMGRD_IPDETECT_FWMARK 2

/* WAN ifup 事件的合并窗口(毫秒)：PPPoE 起来时 wan/wan6 会连着各发一个 ifup */
#define TUMGRD_WAN_EVENT_COALESCE_MS 1000

/* IP 探测 HTTP 请求的 connect/send/recv 超时(秒) */
#define TUMGRD_IPDETECT_TIMEOUT_S 5

/* 子进程执行(tuctl_client/ktuctl)的 deadline(秒)：超时则强杀子进程组，本次 reconcile 记为失败。
 * 测试构建会在编译时改小（见 tests/CMakeLists.txt），否则测一次要等 90 秒 */
#ifndef TUMGRD_SUBPROC_TIMEOUT_S
#define TUMGRD_SUBPROC_TIMEOUT_S 90
#endif

/* deadline 到期后重新武装 alarm 的间隔(秒)：保证之后每个阻塞 syscall 都能被打断 */
#ifndef TUMGRD_SUBPROC_TIMEOUT_RETRY_S
#define TUMGRD_SUBPROC_TIMEOUT_RETRY_S 5
#endif

#define TUMGRD_STATUS_ACTIVE  "active"
#define TUMGRD_STATUS_ERROR   "error"
#define TUMGRD_STATUS_SYNCING "syncing"

#endif // TUMGRD_H
