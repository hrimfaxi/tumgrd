/* ip_check_url 的校验规则。纯函数，不需要网络。 */
#include "ipdetect.h"
#include "log.h"

#include <stdio.h>

static int failures;

#define ACCEPT(url)                                                                                                            \
  do {                                                                                                                         \
    if (ipdetect_check_url(url) != 0) {                                                                                        \
      printf("  FAIL: should accept \"%s\"\n", url);                                                                           \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

#define REJECT(url)                                                                                                            \
  do {                                                                                                                         \
    if (ipdetect_check_url(url) == 0) {                                                                                        \
      printf("  FAIL: should reject \"%s\"\n", url);                                                                           \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

int main(void) {
  log_verbosity = -1;

  /* 空串 = 用默认 URL */
  ACCEPT("");
  /* 裸主机名是存量配置的写法，按 http 处理 */
  ACCEPT("ip.3322.net");
  ACCEPT("1.2.3.4");
  /* scheme 大小写不敏感（RFC 3986） */
  ACCEPT("http://ip.3322.net/");
  ACCEPT("HTTP://ip.3322.net/");
  ACCEPT("Http://ifconfig.me/ip");
  /* IPv6 字面量、自定义端口和路径 */
  ACCEPT("http://[2001:db8::1]/");
  ACCEPT("http://host:8080/p?q=1");
  ACCEPT("http://host:80");

  /* 只支持明文 http */
  REJECT("https://ifconfig.me");
  REJECT("HTTPS://ifconfig.me");
  REJECT("ftp://x/");
  /* 不合法的端口和主机 */
  REJECT("http://host:0/");
  REJECT("http://");
  REJECT("host:99999/");
  /* 控制字符：CRLF 会注入 HTTP 头或日志行 */
  REJECT("http://host/a\r\nX: 1");
  REJECT("http://host/a\nX: 1");
  REJECT("http://host\x01/a");
  REJECT("http://host/\x7f");

  printf("%s (%d failure(s))\n", failures ? "FAILED" : "ok", failures);
  return failures ? 1 : 0;
}
