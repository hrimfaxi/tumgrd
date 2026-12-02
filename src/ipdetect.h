#pragma once

#include <stddef.h>

int  detect_public_ip(const char *url, const char *ip_version, char *out, size_t out_len);
void set_ipdetect_fwmark(int mark);

/* 校验 ip_check_url 能否被 detect_public_ip 使用：空串表示用默认值，仅 http:// 或
 * 不带 scheme 的裸主机名合法。返回 0 表示合法。 */
int ipdetect_check_url(const char *url);
