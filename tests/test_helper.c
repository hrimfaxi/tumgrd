/* helper.c 里被当作"标识符/主机名"使用的校验函数。
 *
 * is_safe_id() 的契约是"非空、不含控制字符与空格"。它是 uid / xor / server_host
 * 的同一道门，所以边界要钉死：IPv6 字面量带冒号，必须放行；换行必须拒绝
 * （换行会破坏 tumgr status 的列对齐，也可能伪造日志行）。 */
#include "helper.h"
#include "log.h"

#include <stdio.h>

static int failures;

#define SAFE(s)                                                                                                                \
  do {                                                                                                                         \
    if (!is_safe_id(s)) {                                                                                                      \
      printf("  FAIL: should accept \"%s\"\n", s);                                                                             \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

#define UNSAFE(s)                                                                                                              \
  do {                                                                                                                         \
    if (is_safe_id(s)) {                                                                                                       \
      printf("  FAIL: should reject \"%s\"\n", s);                                                                             \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

int main(void) {
  log_verbosity = -1;

  /* 常见 uid 与主机名 */
  SAFE("node-1");
  SAFE("a.b.c");
  SAFE("example.com");
  SAFE("192.168.1.1");
  /* IPv6 字面量带冒号：server_host 用它时必须放行 */
  SAFE("2001:db8::1");
  SAFE("::1");
  SAFE("fe80::1%eth0");
  SAFE("[2001:db8::1]");

  /* 空、控制字符、DEL、空格都会破坏日志或 tumgr 的表格 */
  UNSAFE("");
  UNSAFE("has space");
  UNSAFE("line\nbreak");
  UNSAFE("tab\there");
  UNSAFE("cr\rhere");
  UNSAFE("bell\x07");
  UNSAFE("del\x7f");

  printf("%s (%d failure(s))\n", failures ? "FAILED" : "ok", failures);
  return failures ? 1 : 0;
}
