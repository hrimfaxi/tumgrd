#pragma once

#include "db.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* register 请求里已经解析出来的字段。字符串为 NULL 表示请求里没带这个字段
 * （与"带了空串"不同：更新时没带的字段要保留旧值）。 */
struct tumgrd_register_request {
  const char *uid;
  const char *server_host;
  int         server_port;
  int         client_port;
  const char *psk;

  const char *description;    /* NULL = 保留旧值 */
  const char *client_comment; /* NULL = 保留旧值 */
  bool        has_memlimit;
  int         memlimit;
  const char *ip_check_url; /* NULL = 保留旧值 */
  /* 约定传已归一化的值（tumgrd_normalize_ip_version）：ubus 侧要先拿它做主键查库；
   * NULL 或空串表示自动 */
  const char *ip_version;
  const char *xor_key; /* NULL = 不改 */
  bool        has_lifetime;
  int64_t     lifetime;
};

enum tumgrd_register_result {
  TUMGRD_REGISTER_OK      = 0,
  TUMGRD_REGISTER_ERROR   = -1, /* 内部错误（随机密钥生成失败等） */
  TUMGRD_REGISTER_INVALID = 1,  /* 参数不合法，对应 ubus invalid_argument */
};

/* 把 ip_version 归一化成 "ipv4"/"ipv6"/""（自动）；不认识的值返回 -1 */
int tumgrd_normalize_ip_version(const char *in, char *out, size_t out_len);

/*
 * 校验一次 register 请求并算出要落库的节点。
 *
 * old_node 为 NULL 表示新建（此时 lifetime 取 default_lifetime、last_applied_at 取 now，
 * 并在 enable_xor 时生成随机密钥）；非 NULL 表示更新：从 old_node 出发，只覆盖请求里
 * 带了的字段，未带的保留旧值（description / client_comment / memlimit / ip_check_url /
 * xor / lifetime）。新建还是更新调用方本来就知道（它查过库），不再回传。
 */
int tumgrd_register_merge(const struct tumgrd_register_request *req, const struct tumgrd_node *old_node, bool enable_xor,
                          int64_t default_lifetime, int64_t now, struct tumgrd_node *out, bool *set_lifetime);

// vim: set sw=2 ts=2 et:
