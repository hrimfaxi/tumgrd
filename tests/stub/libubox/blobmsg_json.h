/* 主机侧测试用的最小 blobmsg 假实现（声明 + 不透明表示）。
 *
 * 真实 libubox 的 blob 是紧凑的二进制缓冲，主机上没有它（见 tests/stub/libubus.h），
 * 但 ubus_if.c 的策略层只有 parse / get_* / add_* 这几件事。这里用一棵简单的节点树
 * 代替二进制布局：字段名、类型和取值的语义与 libubox 一致，测试用同一套 add_* 构造
 * 请求、用 fake_ubus.h 的辅助函数读取回复。实现见 tests/stub/fake_ubus.c。 */
#ifndef TUMGRD_TEST_LIBUBOX_BLOBMSG_H
#define TUMGRD_TEST_LIBUBOX_BLOBMSG_H

#include <stdint.h>

#include "../libubus.h"

enum blobmsg_type {
  BLOBMSG_TYPE_UNSPEC,
  BLOBMSG_TYPE_ARRAY,
  BLOBMSG_TYPE_TABLE,
  BLOBMSG_TYPE_STRING,
  BLOBMSG_TYPE_INT64,
  BLOBMSG_TYPE_INT32,
  BLOBMSG_TYPE_INT16,
  BLOBMSG_TYPE_INT8,
  BLOBMSG_TYPE_BOOL = BLOBMSG_TYPE_INT8,
};

struct blobmsg_policy {
  const char *name;
  int         type;
};

struct blob_attr {
  struct blob_attr *next;
  const char       *name;
  int               type;
  uint64_t          u;     /* 整数 / 布尔值 */
  const char       *s;     /* 字符串 */
  struct blob_attr *child; /* 表 / 数组的第一个成员 */
};

struct blob_buf {
  struct blob_attr  root;      /* 顶层消息根：child 是第一个成员 */
  struct blob_attr *head;      /* 指向 root，对应 libubox 的 blob_buf.head */
  struct blob_attr **tail;     /* 当前插入点 */
  struct blob_attr **stack[8]; /* open_table/open_array 保存的外层插入点 */
  int                depth;
};

void blob_buf_init(struct blob_buf *buf, int id);
void blob_buf_free(struct blob_buf *buf);

int blobmsg_parse(const struct blobmsg_policy *policy, int policy_len, struct blob_attr **tb, void *data, int len);

const char *blobmsg_get_string(const struct blob_attr *attr);
uint32_t    blobmsg_get_u32(const struct blob_attr *attr);
uint8_t     blobmsg_get_u8(const struct blob_attr *attr);

int   blobmsg_add_string(struct blob_buf *buf, const char *name, const char *string);
int   blobmsg_add_u32(struct blob_buf *buf, const char *name, uint32_t val);
int   blobmsg_add_u64(struct blob_buf *buf, const char *name, uint64_t val);
int   blobmsg_add_u8(struct blob_buf *buf, const char *name, uint8_t val);
void *blobmsg_open_array(struct blob_buf *buf, const char *name);
void  blobmsg_close_array(struct blob_buf *buf, void *cookie);
void *blobmsg_open_table(struct blob_buf *buf, const char *name);
void  blobmsg_close_table(struct blob_buf *buf, void *cookie);

void *blob_data(const struct blob_attr *attr);
int   blob_len(const struct blob_attr *attr);

#endif
