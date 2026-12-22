/* IP 检测服务响应体的地址判定：只接受全球可路由地址。
 * test_ipcheck 测的是 URL 语法，这里测的是响应体里拿到的地址。 */
#include "fake_http.h"
#include "ipdetect.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                                                                            \
  do {                                                                                                                         \
    if (!(cond)) {                                                                                                             \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                                 \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

/* want_ok: 1 期望接受，0 期望拒绝 */
static void probe(const char *body, const char *ip_version, int want_ok) {
  char  url[64];
  char  ip[64] = {0};
  int   port   = 0;
  pid_t server = fake_http_start(body, 0, &port, NULL);
  int   rc;

  if (server <= 0) {
    printf("  FAIL: cannot start the fake http server\n");
    failures++;
    return;
  }

  snprintf(url, sizeof(url), "http://127.0.0.1:%d/", port);
  rc = detect_public_ip(url, ip_version, ip, sizeof(ip));

  if ((rc == 0) != (want_ok != 0)) {
    printf("  FAIL: body \"%.40s\" ver=%s expected %s, got %s\n", body, ip_version ? ip_version : "auto",
           want_ok ? "accept" : "reject", rc == 0 ? "accept" : "reject");
    failures++;
  }

  fake_http_stop(server);
}

int main(void) {
  log_verbosity = -1;

  /* 正常情况 */
  probe("1.2.3.4\n", "ipv4", 1);
  probe("1.2.3.4\n", NULL, 1);
  probe("2001:4860:4860::8888\n", "ipv6", 1);
  /* 容错格式：JSON、含单个地址的文本 */
  probe("{\"ip\":\"1.2.3.4\",\"country\":\"US\"}", "ipv4", 1);
  probe("Your IP is 1.2.3.4\n", "ipv4", 1);

  /* IPv4 私有 / 保留 */
  probe("192.168.1.1\n", "ipv4", 0);
  probe("10.20.30.40\n", "ipv4", 0);
  probe("172.20.1.1\n", "ipv4", 0);
  probe("100.64.5.5\n", "ipv4", 0);
  probe("127.0.0.1\n", "ipv4", 0);
  probe("169.254.1.1\n", "ipv4", 0);
  probe("224.0.0.1\n", "ipv4", 0);
  probe("255.255.255.255\n", "ipv4", 0);
  /* 基准测试与文档地址 */
  probe("198.18.0.1\n", "ipv4", 0);
  probe("192.0.2.1\n", "ipv4", 0);
  probe("198.51.100.1\n", "ipv4", 0);
  probe("203.0.113.9\n", "ipv4", 0);

  /* 强制门户/路由器状态页：200 + HTML，页里是内网地址 */
  probe("<html><body>Portal at 192.168.1.1, gateway 10.0.0.1</body></html>", "ipv4", 0);

  /* IPv6 保留 */
  probe("fe80::1\n", "ipv6", 0);
  probe("fd00::1\n", "ipv6", 0);
  probe("fec0::1\n", "ipv6", 0);        /* fec0::/10 站点本地（已弃用），既非 fc00::/7 也非链路本地 */
  probe("::1\n", "ipv6", 0);
  probe("::ffff:1.2.3.4\n", "ipv6", 0);
  probe("2001:db8::1\n", "ipv6", 0);
  probe("2001::1\n", "ipv6", 0);        /* 2001::/32 Teredo：不在全球路由表，远端连不到 */
  probe("2001:2::1\n", "ipv6", 0);      /* 2001:2::/48 基准测试 */
  probe("2001:3::1\n", "ipv6", 1);      /* 2001:3::/32 AMT：IANA 标为 Globally Reachable，不能误拒 */
  probe("3fff::1\n", "ipv6", 0);        /* 3fff::/20 文档 */
  probe("2002::1\n", "ipv6", 0);        /* 2002::/16 6to4 */
  probe("64:ff9b::1.2.3.4\n", "ipv6", 0); /* NAT64 知名前缀 */
  probe("100::1\n", "ipv6", 0);

  /* 地址族不匹配 */
  probe("2001:4860:4860::8888\n", "ipv4", 0);

  /* 大响应体：常见的 geo-IP 接口把地址放在几百字节之后，不能在 512 字节处就被截掉 */
  {
    char body[1024];

    memset(body, 'x', 700);
    snprintf(body + 700, sizeof(body) - 700, " {\"ip\":\"1.2.3.4\"}\n");
    probe(body, "ipv4", 1);
  }
  /* 反过来：地址在前 512 字节内、后面的填充再长也要照常认出 */
  {
    char   body[1024];
    size_t len;

    snprintf(body, sizeof(body), "{\"ip\":\"1.2.3.4\",\"pad\":\"");
    len = strlen(body);
    memset(body + len, 'x', 700);
    memcpy(body + len + 700, "\"}\n", 4);
    probe(body, "ipv4", 1);
  }

  /* SO_MARK 打不上必须让探测失败：否则探测可能走隧道，拿到的不是本机公网 IP。
   * no_mark_shim.c 平时把 EPERM 伪装成成功；这里让它保留真实失败。 */
  {
    char  url[64];
    char  ip[64] = {0};
    int   port   = 0;
    pid_t server = fake_http_start("1.2.3.4\n", 0, &port, NULL);

    if (server <= 0) {
      printf("  FAIL: cannot start the fake http server\n");
      failures++;
    } else {
      snprintf(url, sizeof(url), "http://127.0.0.1:%d/", port);
      setenv("TUMGRD_TEST_SO_MARK_FAIL", "1", 1);
      if (detect_public_ip(url, "ipv4", ip, sizeof(ip)) == 0) {
        printf("  FAIL: probe must fail when SO_MARK cannot be set\n");
        failures++;
      }
      unsetenv("TUMGRD_TEST_SO_MARK_FAIL");
      fake_http_stop(server);
    }
  }

  printf("%s (%d failure(s))\n", failures ? "FAILED" : "ok", failures);
  return failures ? 1 : 0;
}
