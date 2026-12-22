/* 测试侧读取假 ubus 回复的辅助函数（实现见 fake_ubus.c）。 */
#ifndef TUMGRD_TEST_FAKE_UBUS_H
#define TUMGRD_TEST_FAKE_UBUS_H

#include <libubox/blobmsg_json.h>
#include <libubus.h>
#include <stdbool.h>

/* 丢掉上一条回复记录（handler 没回复时测试要能分辨） */
void fake_ubus_reset_reply(void);

/* 最近一次 ubus_send_reply 的顶层字段；找不到返回 NULL */
const struct blob_attr *fake_reply_field(const char *name);
const char             *fake_reply_string(const char *name);
bool                    fake_reply_bool(const char *name);
uint64_t                fake_reply_u64(const char *name);

#endif
