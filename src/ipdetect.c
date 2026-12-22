#include "ipdetect.h"
#include "helper.h"
#include "log.h"
#include "try.h"
#include "tumgrd.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* 全局 SO_MARK 值，默认 2，由 main 通过 set_ipdetect_fwmark() 设置 */
static int g_ipdetect_fwmark = TUMGRD_IPDETECT_FWMARK;

void set_ipdetect_fwmark(int mark) {
  g_ipdetect_fwmark = mark;
}

/* 解析缓存：getaddrinfo 是阻塞的，而探测全在唯一的 uloop 线程里同步跑。
 * 上游 DNS 坏掉时它会按 resolv.conf 的 timeout × attempts 阻塞（musl 下约 10 秒），
 * 期间所有 ubus 方法和 reconcile 一起冻结，每 60 秒来一次。所以解析结果缓存复用：
 * 只有连续探测失败才重新解析；解析本身失败后冷却一段时间再试，避免每个周期都撞
 * 同一次阻塞。缓存的地址打不上 mark 也一样会被拒绝，见 http_get_with_mark。 */
#define IPDETECT_DNS_CACHE_SLOTS      4
#define IPDETECT_DNS_MAX_ADDRS        4
#define IPDETECT_DNS_FAIL_THRESHOLD   2
#define IPDETECT_DNS_RETRY_COOLDOWN_S 300

struct dns_cache_entry {
  bool                    used;
  char                    host[256]; /* 合法 DNS 名最长 253 字节 */
  int                     family;    /* hints.ai_family: AF_UNSPEC 或 AF_INET6 */
  struct sockaddr_storage addr[IPDETECT_DNS_MAX_ADDRS];
  socklen_t               addr_len[IPDETECT_DNS_MAX_ADDRS];
  size_t                  addr_count;
  int                     consecutive_failures;
  bool                    resolve_needed;
  int64_t                 next_resolve_at; /* 单调时钟秒数，不受 NTP 回拨影响 */
};

static struct dns_cache_entry g_dns_cache[IPDETECT_DNS_CACHE_SLOTS];

/* 冷却时间是"多久以后"的相对量：用墙钟算的话，NTP 一校时往回跳，冷却会被拉长
 * 好几倍（DNS 恢复后 IP 更新一直不跑）。单调时钟只往前走。 */
static int64_t ipdetect_monotonic_s(void) {
  struct timespec ts;

  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return 0;
  }
  return (int64_t) ts.tv_sec;
}

static struct dns_cache_entry *dns_cache_get(const char *host, int family) {
  struct dns_cache_entry *slot = NULL;
  size_t                  i;

  if (!host || strlen(host) >= sizeof(slot->host)) {
    return NULL;
  }

  for (i = 0; i < IPDETECT_DNS_CACHE_SLOTS; i++) {
    struct dns_cache_entry *e = &g_dns_cache[i];

    if (e->used && e->family == family && strcmp(e->host, host) == 0) {
      return e;
    }
    if (!e->used && !slot) {
      slot = e;
    }
  }
  if (!slot) {
    slot = &g_dns_cache[0]; /* 槽用满了就顶掉第一个 */
  }

  memset(slot, 0, sizeof(*slot));
  slot->used           = true;
  slot->family         = family;
  slot->resolve_needed = true;
  copy_string(slot->host, sizeof(slot->host), host);

  return slot;
}

static void sockaddr_set_port(struct sockaddr_storage *ss, int port) {
  if (ss->ss_family == AF_INET) {
    ((struct sockaddr_in *) ss)->sin_port = htons((uint16_t) port);
  } else if (ss->ss_family == AF_INET6) {
    ((struct sockaddr_in6 *) ss)->sin6_port = htons((uint16_t) port);
  }
}

/* 解析 host（带缓存），把最多 max_addrs 个地址拷贝到调用方的数组里。
 * 返回地址数量；0 表示解析失败且没有可复用的旧地址。端口不在缓存里，由调用方按需设置。 */
static size_t resolve_host_cached(const char *host, int family, struct sockaddr_storage *addrs, socklen_t *lens,
                                  size_t max_addrs) {
  struct dns_cache_entry *e   = dns_cache_get(host, family);
  int64_t                 now = ipdetect_monotonic_s();
  size_t                  i, n;

  if (!e) {
    return 0;
  }

  if (e->resolve_needed && e->next_resolve_at <= now) {
    struct addrinfo hints, *res = NULL, *rp;
    int             gai_ret;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = family;
    hints.ai_socktype = SOCK_STREAM;

    gai_ret = getaddrinfo(host, "0", &hints, &res);
    if (gai_ret != 0) {
      log_error("[ipdetect] getaddrinfo failed for %s: %s", host, gai_strerror(gai_ret));
      e->next_resolve_at = now + IPDETECT_DNS_RETRY_COOLDOWN_S;
    } else {
      e->addr_count = 0;
      for (rp = res; rp && e->addr_count < IPDETECT_DNS_MAX_ADDRS; rp = rp->ai_next) {
        if (rp->ai_family != AF_INET && rp->ai_family != AF_INET6) {
          continue;
        }
        if ((size_t) rp->ai_addrlen > sizeof(e->addr[0])) {
          continue;
        }
        memset(&e->addr[e->addr_count], 0, sizeof(e->addr[0]));
        memcpy(&e->addr[e->addr_count], rp->ai_addr, rp->ai_addrlen);
        e->addr_len[e->addr_count] = rp->ai_addrlen;
        e->addr_count++;
      }
      freeaddrinfo(res);
      if (e->addr_count == 0) {
        /* 解析协议上成功但没给出可用地址：与解析失败一样按冷却处理 */
        e->next_resolve_at = now + IPDETECT_DNS_RETRY_COOLDOWN_S;
      } else {
        e->resolve_needed       = false;
        e->consecutive_failures = 0;
        e->next_resolve_at      = 0;
      }
    }
  }

  if (e->addr_count == 0) {
    return 0;
  }

  n = e->addr_count < max_addrs ? e->addr_count : max_addrs;
  for (i = 0; i < n; i++) {
    memcpy(&addrs[i], &e->addr[i], sizeof(addrs[i]));
    lens[i] = e->addr_len[i];
  }

  return n;
}

/* 用缓存地址发起连接失败：连续失败到阈值就要求下次重新解析（DNS 可能换了地址） */
static void note_resolve_probe_failed(const char *host, int family) {
  struct dns_cache_entry *e = dns_cache_get(host, family);

  if (!e) {
    return;
  }
  e->consecutive_failures++;
  if (e->consecutive_failures >= IPDETECT_DNS_FAIL_THRESHOLD) {
    e->consecutive_failures = 0;
    e->resolve_needed       = true;
  }
}

static void note_resolve_probe_ok(const char *host, int family) {
  struct dns_cache_entry *e = dns_cache_get(host, family);

  if (e) {
    e->consecutive_failures = 0;
  }
}

static int is_ipv6(const char *s) {
  struct in6_addr addr6;
  return s && inet_pton(AF_INET6, s, &addr6) == 1;
}

/* 检测服务给出的必须是全球可路由地址：私网、回环、链路本地、CGNAT、基准测试、
 * 文档地址、多播等特殊用途前缀都会被拒（列表见下面两张表，不求穷举）。一旦把它们当成隧道地址用，隧道就指向一个到不了的地方，
 * 而且下一轮会因为"IP 没变"不再纠正，故障是静默的。典型场景是强制门户或路由器
 * 状态页返回 200 的 HTML，页里的 192.168.x.x 正好长得像答案。
 * 前缀见 RFC 6890（特殊用途地址登记表）。 */
static const struct {
  uint32_t net;
  uint8_t  bits;
} reserved_v4[] = {
  {0x00000000u, 8},  /* 0/8          本网络 */
  {0x0A000000u, 8},  /* 10/8         私有 */
  {0x64400000u, 10}, /* 100.64/10    CGNAT */
  {0x7F000000u, 8},  /* 127/8        回环 */
  {0xA9FE0000u, 16}, /* 169.254/16   链路本地 */
  {0xAC100000u, 12}, /* 172.16/12    私有 */
  {0xC0000000u, 24}, /* 192.0.0/24   IETF 协议分配 */
  {0xC0000200u, 24}, /* 192.0.2/24   TEST-NET-1 */
  {0xC0A80000u, 16}, /* 192.168/16   私有 */
  {0xC6120000u, 15}, /* 198.18/15    基准测试 */
  {0xC6336400u, 24}, /* 198.51.100/24 TEST-NET-2 */
  {0xCB007100u, 24}, /* 203.0.113/24 TEST-NET-3 */
  {0xE0000000u, 4},  /* 224/4        多播 */
  {0xF0000000u, 4},  /* 240/4        保留 + 广播 */
};

static bool v4_in_prefix(uint32_t addr, uint32_t net, unsigned bits) {
  uint32_t mask = 0xFFFFFFFFu << (32 - bits);

  return (addr & mask) == (net & mask);
}

static bool ipv4_is_public(const struct in_addr *addr) {
  uint32_t a = ntohl(addr->s_addr);
  size_t   i;

  for (i = 0; i < sizeof(reserved_v4) / sizeof(reserved_v4[0]); i++) {
    if (v4_in_prefix(a, reserved_v4[i].net, reserved_v4[i].bits)) {
      return false;
    }
  }

  return true;
}

static bool v6_in_prefix(const struct in6_addr *addr, const uint8_t *prefix, unsigned bits) {
  unsigned full = bits / 8;
  unsigned i;

  for (i = 0; i < full; i++) {
    if (addr->s6_addr[i] != prefix[i]) {
      return false;
    }
  }
  if (bits % 8 != 0) {
    uint8_t mask = (uint8_t) (0xFF << (8 - bits % 8));

    return (addr->s6_addr[full] & mask) == (prefix[full] & mask);
  }

  return true;
}

/* IPv6 特殊用途前缀（IANA IPv6 Special-Purpose Address Registry 里的常见项，不是穷举）。
 * 这里列的是"本项目不接受作为公网端点"的特殊用途前缀（Teredo 是过渡机制，按端点策略拒绝），
 * 不是"不可能被路由"。不要整段封父前缀：2001::/23 里的 2001:3::/32（AMT）和
 * 2001:1::1/128 在 IANA 里是 Globally Reachable，封掉就是误拒。 */
static const struct {
  uint8_t prefix[16];
  uint8_t bits;
} reserved_v6[] = {
  {{0x01, 0x00}, 64},                         /* 100::/64      丢弃专用 */
  {{0x20, 0x01}, 32},                         /* 2001::/32     Teredo */
  {{0x20, 0x01, 0x00, 0x02}, 48},             /* 2001:2::/48   基准测试 */
  {{0x20, 0x01, 0x00, 0x10}, 28},             /* 2001:10::/28  ORCHID（已废弃） */
  {{0x20, 0x01, 0x00, 0x20}, 28},             /* 2001:20::/28  ORCHIDv2 */
  {{0x20, 0x01, 0x0d, 0xb8}, 32},             /* 2001:db8::/32 文档 */
  {{0x20, 0x02}, 16},                         /* 2002::/16     6to4（已废弃） */
  {{0xfe, 0xc0}, 10},                         /* fec0::/10     站点本地（RFC 3879 已弃用） */
  {{0x3f, 0xff}, 20},                         /* 3fff::/20     文档 */
  {{0x00, 0x64, 0xff, 0x9b}, 96},             /* 64:ff9b::/96  NAT64 知名前缀 */
  {{0x00, 0x64, 0xff, 0x9b, 0x00, 0x01}, 48}, /* 64:ff9b:1::/48 NAT64 本地使用 */
};

static bool ipv6_is_public(const struct in6_addr *addr) {
  size_t i;

  if (IN6_IS_ADDR_UNSPECIFIED(addr) || IN6_IS_ADDR_LOOPBACK(addr) || IN6_IS_ADDR_LINKLOCAL(addr) ||
      IN6_IS_ADDR_MULTICAST(addr) || IN6_IS_ADDR_V4MAPPED(addr) || IN6_IS_ADDR_V4COMPAT(addr)) {
    return false;
  }
  if ((addr->s6_addr[0] & 0xfe) == 0xfc) {
    return false; /* fc00::/7 唯一本地地址 */
  }

  for (i = 0; i < sizeof(reserved_v6) / sizeof(reserved_v6[0]); i++) {
    if (v6_in_prefix(addr, reserved_v6[i].prefix, reserved_v6[i].bits)) {
      return false;
    }
  }

  return true;
}

/* 按地址族接受一个候选 IP，非公网地址只记 debug 日志后跳过 */
static int accept_ip(const char *s, int family, char *out, size_t out_len) {
  struct in_addr  addr4;
  struct in6_addr addr6;

  if ((family == 0 || family == 4) && s && inet_pton(AF_INET, s, &addr4) == 1) {
    if (ipv4_is_public(&addr4)) {
      copy_string(out, out_len, s);
      return 0;
    }
    log_debug("[ipdetect] rejecting non-public address %s", s);
    return -1;
  }

  if ((family == 0 || family == 6) && s && inet_pton(AF_INET6, s, &addr6) == 1) {
    if (ipv6_is_public(&addr6)) {
      copy_string(out, out_len, s);
      return 0;
    }
    log_debug("[ipdetect] rejecting non-public address %s", s);
    return -1;
  }

  return -1;
}

static int ip_family_from_version(const char *ip_version) {
  if (!ip_version || ip_version[0] == '\0') {
    return 0;
  }

  if (streqcase(ip_version, "ipv4")) {
    return 4;
  }

  if (streqcase(ip_version, "ipv6")) {
    return 6;
  }

  return 0;
}

/* text 会被就地 trim，调用方传进来的是用完即弃的响应体缓冲 */
static int extract_ip(char *text, const char *ip_version, char *out, size_t out_len) {
  char *p;
  int   family;

  if (!text || !out || out_len == 0) {
    return -1;
  }

  trim_inplace(text);

  family = ip_family_from_version(ip_version);

  /*
   * 最常见情况：响应体本身就是一个 IP
   */
  if (accept_ip(text, family, out, out_len) == 0) {
    return 0;
  }

  /*
   * 容错：从文本里按空白/换行/引号/尖括号切 token 抽 IP
   */
  p = text;
  while (*p) {
    char   token[128];
    size_t n = 0;

    while (*p && (isspace((unsigned char) *p) || *p == '"' || *p == '\'' || *p == '<' || *p == '>' || *p == ',' || *p == ';')) {
      p++;
    }

    if (!*p) {
      break;
    }

    while (*p && !isspace((unsigned char) *p) && *p != '"' && *p != '\'' && *p != '<' && *p != '>' && *p != ',' && *p != ';') {
      if (n + 1 < sizeof(token)) {
        token[n++] = *p;
      }
      p++;
    }

    token[n] = '\0';

    if (token[0] == '\0') {
      continue;
    }

    if (accept_ip(token, family, out, out_len) == 0) {
      return 0;
    }
  }

  return -1;
}

/*
 * 通过连接外部 IPv6 主机获取本机 WAN IPv6 地址
 * 原理：connect() 后 getsockname() 返回的是内核选路后的源地址
 * 只有能出网的全球单播地址才算数，判定规则与 HTTP 探测一致（ipv6_is_public）
 */
static int detect_ipv6_wan_by_connect(const char *host, int port, char *out, size_t out_len) {
  int                     sockfd = -1;
  int                     err;
  struct sockaddr_storage local_addr;
  socklen_t               addr_len = sizeof(local_addr);
  void                   *addr_ptr = NULL;
  const char             *addr_str = NULL;

  if (!out || out_len == 0) {
    return -1;
  }

  out[0] = '\0';

  if (!host || host[0] == '\0') {
    host = "ipv6.baidu.com";
  }
  if (port <= 0 || port > 65535) {
    port = 80;
  }

  /* 尝试连接第一个可用的地址 */
  {
    struct sockaddr_storage addrs[IPDETECT_DNS_MAX_ADDRS];
    socklen_t               lens[IPDETECT_DNS_MAX_ADDRS];
    size_t                  n_addrs = resolve_host_cached(host, AF_INET6, addrs, lens, IPDETECT_DNS_MAX_ADDRS);
    size_t                  i;

    if (n_addrs == 0) {
      log_error("[ipdetect] cannot resolve %s", host);
      err = -1;
      goto err_cleanup;
    }

    for (i = 0; i < n_addrs; i++) {
      sockaddr_set_port(&addrs[i], port);
      sockfd = socket(addrs[i].ss_family, SOCK_STREAM, 0);
      if (sockfd < 0) {
        continue;
      }

      /* 打上 fwmark 避免被透明代理劫持。打不上 mark 的探测可能走隧道，拿到的
       * 是本端出口地址而不是 WAN 地址，所以直接判失败，不能继续。 */
      if (setsockopt(sockfd, SOL_SOCKET, SO_MARK, &g_ipdetect_fwmark, sizeof(g_ipdetect_fwmark)) < 0) {
        log_error("[ipdetect] SO_MARK failed (IPv6 connect): %s (refusing to probe without mark)", strerror(errno));
        close(sockfd);
        sockfd = -1;
        err    = -1;
        goto err_cleanup;
      }

      // ---- 非阻塞 connect 实现超时 ----
      int flags = fcntl(sockfd, F_GETFL, 0);
      fcntl(sockfd, F_SETFL, flags | O_NONBLOCK);

      int ret = connect(sockfd, (struct sockaddr *) &addrs[i], lens[i]);
      if (ret < 0 && errno != EINPROGRESS) {
        close(sockfd);
        sockfd = -1;
        continue;
      }

      if (ret < 0 && errno == EINPROGRESS) {
        fd_set         wfds;
        struct timeval tv;

        FD_ZERO(&wfds);
        FD_SET(sockfd, &wfds);
        tv.tv_sec  = 3;
        tv.tv_usec = 0;

        ret = select(sockfd + 1, NULL, &wfds, NULL, &tv);
        if (ret <= 0) {
          close(sockfd);
          sockfd = -1;
          continue;
        }

        int       so_error;
        socklen_t len = sizeof(so_error);
        getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &so_error, &len);
        if (so_error != 0) {
          close(sockfd);
          sockfd = -1;
          continue;
        }
      }

      // 连接成功，恢复阻塞模式（可选）
      fcntl(sockfd, F_SETFL, flags);
      break;
    }
  }

  if (sockfd < 0) {
    note_resolve_probe_failed(host, AF_INET6);
    err = -1;
    log_error("[ipdetect] failed to connect to %s:%d", host, port);
    goto err_cleanup;
  }
  note_resolve_probe_ok(host, AF_INET6);

  try2(getsockname(sockfd, (struct sockaddr *) &local_addr, &addr_len), "[ipdetect] getsockname failed");

  if (local_addr.ss_family != AF_INET6) {
    log_error("[ipdetect] unexpected address family: %d", (int) local_addr.ss_family);
    err = -1;
    goto err_cleanup;
  }

  struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *) &local_addr;
  addr_ptr                  = &sin6->sin6_addr;

  addr_str = inet_ntop(AF_INET6, addr_ptr, out, out_len);
  if (!addr_str) {
    log_error("[ipdetect] inet_ntop failed");
    err = -1;
    goto err_cleanup;
  }

  /* 与 HTTP 探测同一套公网判定：链路本地、Teredo、6to4、NAT64、ULA 都不能用 */
  if (!ipv6_is_public(&sin6->sin6_addr)) {
    log_error("[ipdetect] got non-public address %s, not a WAN address", out);
    err = -1;
    goto err_cleanup;
  }

  err = 0;

err_cleanup:
  if (sockfd >= 0) {
    close(sockfd);
    sockfd = -1;
  }

  return err;
}

/**
 * 判断 url 是否带显式 scheme（形如 scheme://）。
 * 仅 http:// 受支持；https 及其它 scheme 一律拒绝，
 * 无 scheme 的裸主机名（如存量配置 ip.3322.net）按 http 处理。
 */
static bool has_url_scheme(const char *url) {
  const unsigned char *p = (const unsigned char *) url;

  if (!isalpha(*p))
    return false;
  p++;
  while (*p && (isalnum(*p) || *p == '+' || *p == '-' || *p == '.')) {
    p++;
  }
  return strncmp((const char *) p, "://", 3) == 0;
}

/**
 * 解析 URL，提取 scheme、host、port、path。
 * 仅支持 http 协议，遇到 https 或其他 scheme 返回 -1。
 * 支持 IPv6 字面量 [addr] 格式。
 * 若 URL 为空，则返回 -1。
 */
static int parse_url_host_path(const char *url, char *host, size_t host_size, int *port, char *path, size_t path_size) {
  const char *p = url;
  const char *host_start, *host_end;
  const char *port_start = NULL;
  const char *path_start;
  size_t      host_len, path_len;
  long        port_num;

  if (!url || url[0] == '\0')
    return -1;

  /* 检查 scheme：仅支持 http；https 或其它显式 scheme 一律拒绝 */
  if (!has_url_scheme(url)) {
    /* 无 scheme 的裸主机名按 http 处理，兼容存量 ip.3322.net 配置 */
    log_debug("[ipdetect] URL without scheme, assuming http: %s", url);
  } else if (strncasecmp(url, "http://", 7) == 0) { /* scheme 大小写不敏感（RFC 3986） */
    p += 7;
  } else {
    log_error("[ipdetect] unsupported URL scheme: %s (only http:// supported)", url);
    return -1;
  }

  /* 处理 IPv6 字面量 */
  if (*p == '[') {
    host_start              = p + 1;
    const char *bracket_end = strchr(host_start, ']');
    if (!bracket_end) {
      log_error("[ipdetect] missing ']' in IPv6 URL: %s", url);
      return -1;
    }
    host_end = bracket_end;
    p        = bracket_end + 1;
  } else {
    host_start = p;
    host_end   = host_start;
    while (*host_end != '\0' && *host_end != '/' && *host_end != ':') {
      host_end++;
    }
    p = host_end;
  }

  host_len = (size_t) (host_end - host_start);
  if (host_len >= host_size) {
    log_error("[ipdetect] host too long in URL: %s", url);
    return -1;
  }
  if (host_len == 0) {
    log_error("[ipdetect] empty host in URL: %s", url);
    return -1;
  }
  memcpy(host, host_start, host_len);
  host[host_len] = '\0';

  /* 解析端口 */
  if (*p == ':') {
    p++;
    port_start = p;
    while (isdigit((unsigned char) *p))
      p++;
    if (p == port_start) {
      log_error("[ipdetect] invalid port in URL: %s", url);
      return -1;
    }
    port_num = strtol(port_start, NULL, 10);
    if (port_num < 1 || port_num > 65535) {
      log_error("[ipdetect] port out of range in URL: %s", url);
      return -1;
    }
    *port = (int) port_num;
  } else {
    *port = TUMGRD_DEFAULT_IP_CHECK_PORT;
  }

  /* 解析 path */
  if (*p == '/') {
    path_start = p;
  } else if (*p == '\0') {
    path_start = "/";
  } else {
    log_error("[ipdetect] unexpected char after host:port in URL: %s", url);
    return -1;
  }

  path_len = strlen(path_start);
  if (path_len >= path_size) {
    log_error("[ipdetect] path too long in URL: %s", url);
    return -1;
  }
  strcpy(path, path_start);

  return 0;
}

int ipdetect_check_url(const char *url) {
  char host[128];
  char path[256];
  int  port = TUMGRD_DEFAULT_IP_CHECK_PORT;

  if (!url || url[0] == '\0') {
    return 0; /* 空串 = 用默认 URL */
  }

  return parse_url_host_path(url, host, sizeof(host), &port, path, sizeof(path));
}

/* HTTP 响应（header+body）缓冲尺寸；detect_public_ip 的 body 缓冲同尺寸，
 * 这样 extract_ip 拿到的就是 http_get_with_mark 已经读到的全部 body */
#define IPDETECT_RESPONSE_MAX 4096

/**
 * 内部 HTTP GET 请求，打上 SO_MARK=2 绕过 xtp-rs。
 * 只支持 HTTP/1.0，端口由参数指定。
 * 会遍历解析缓存里的地址重试连接（解析见 resolve_host_cached）。
 * 读取响应直到 EOF 或缓冲区满，自动跳过 HTTP 头部，只保留 body。
 */
static int http_get_with_mark(const char *host, int port, const char *path, char *out, size_t out_len) {
  int     ret = -1, sock = -1;
  char    request[512];
  char    response[IPDETECT_RESPONSE_MAX] = {0};
  size_t  total                           = 0;
  ssize_t n;
  size_t  req_len, sent;

  if (!host || !path || !out || out_len == 0)
    return -1;

  {
    struct sockaddr_storage addrs[IPDETECT_DNS_MAX_ADDRS];
    socklen_t               lens[IPDETECT_DNS_MAX_ADDRS];
    size_t                  n_addrs = resolve_host_cached(host, AF_UNSPEC, addrs, lens, IPDETECT_DNS_MAX_ADDRS);
    size_t                  i;

    if (n_addrs == 0) {
      log_error("[ipdetect] cannot resolve %s:%d", host, port);
      return -1;
    }

    for (i = 0; i < n_addrs; i++) {
      sockaddr_set_port(&addrs[i], port);
      sock = socket(addrs[i].ss_family, SOCK_STREAM, 0);
      if (sock < 0)
        continue;

      /* 打不上 mark 的探测会走隧道出去，看到的"公网 IP"是隧道出口地址，且不会自愈。
       * 所以这是致命错误：本次探测失败，而不是带着错误标记继续。 */
      if (setsockopt(sock, SOL_SOCKET, SO_MARK, &g_ipdetect_fwmark, sizeof(g_ipdetect_fwmark)) < 0) {
        log_error("[ipdetect] SO_MARK failed: %s (refusing to probe without mark)", strerror(errno));
        close(sock);
        return -1;
      }

      /*
       * 必须设超时:阻塞 socket 上服务端"收下请求但不回包"会让 recv 永久挂起,
       * 单线程 daemon 会整体冻死。Linux 上 SO_SNDTIMEO 同时约束阻塞 connect。
       * 两个 setsockopt 独立调用:RCVTIMEO 是关键项,不能因前者失败被短路跳过。
       */
      {
        struct timeval tv = {.tv_sec = TUMGRD_IPDETECT_TIMEOUT_S, .tv_usec = 0};

        if (setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) < 0) {
          log_error("[ipdetect] SO_SNDTIMEO failed: %s", strerror(errno));
        }
        if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) {
          log_error("[ipdetect] SO_RCVTIMEO failed: %s", strerror(errno));
        }
      }

      if (connect(sock, (struct sockaddr *) &addrs[i], lens[i]) == 0)
        break;

      close(sock);
      sock = -1;
    }
  }

  if (sock < 0) {
    note_resolve_probe_failed(host, AF_UNSPEC);
    log_error("[ipdetect] connect to %s:%d failed", host, port);
    return -1;
  }
  note_resolve_probe_ok(host, AF_UNSPEC);

  /* 构造 HTTP 请求 */
  char host_header[288];
  int  n_host;

  if (is_ipv6(host)) {
    if (port != TUMGRD_DEFAULT_IP_CHECK_PORT) {
      n_host = snprintf(host_header, sizeof(host_header), "[%s]:%d", host, port);
    } else {
      n_host = snprintf(host_header, sizeof(host_header), "[%s]", host);
    }
  } else if (port != TUMGRD_DEFAULT_IP_CHECK_PORT) {
    n_host = snprintf(host_header, sizeof(host_header), "%s:%d", host, port);
  } else {
    n_host = snprintf(host_header, sizeof(host_header), "%s", host);
  }

  if (n_host < 0 || (size_t) n_host >= sizeof(host_header)) {
    log_error("[ipdetect] HTTP Host header too long: [%s]", host_header);
    goto out;
  }

  int n_req = snprintf(request, sizeof(request),
                       "GET %s HTTP/1.1\r\n"
                       "Host: %s\r\n"
                       "User-Agent: Wget/1.21.4\r\n"
                       "Connection: close\r\n"
                       "\r\n",
                       path, host_header);
  if (n_req < 0 || (size_t) n_req >= sizeof(request)) {
    log_error("[ipdetect] HTTP request too long for %s:%d%s", host, port, path);
    goto out;
  }
  req_len = (size_t) n_req;

  /* 确保请求完整发送 */
  sent = 0;
  while (sent < req_len) {
    ssize_t m = send(sock, request + sent, req_len - sent, 0);
    if (m < 0) {
      if (errno == EINTR)
        continue;
      log_error("[ipdetect] send failed: %s", strerror(errno));
      goto out;
    }
    if (m == 0) {
      log_error("[ipdetect] send returned 0");
      goto out;
    }
    sent += (size_t) m;
  }

  /* 循环读取响应 */
  while (total < sizeof(response) - 1) {
    n = recv(sock, response + total, sizeof(response) - 1 - total, 0);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      log_error("[ipdetect] recv failed: %s", strerror(errno));
      goto out;
    }
    if (n == 0)
      break;
    total += n;
  }
  response[total] = '\0';
  if (total == sizeof(response) - 1) {
    log_error("[ipdetect] response truncated (buffer full)");
  }

  /* 检查状态码 */
  if (strncmp(response, "HTTP/", 5) != 0) {
    log_error("[ipdetect] invalid HTTP response");
    goto out;
  }
  const char *status_line = response + 5;
  while (*status_line && *status_line != ' ')
    status_line++;
  while (*status_line == ' ')
    status_line++;
  if (strncmp(status_line, "200", 3) != 0) {
    size_t slen = strcspn(status_line, "\r\n");

    log_error("[ipdetect] HTTP status not 200: %.*s", (int) slen, status_line);
    goto out;
  }

  /* 寻找 header 结束 */
  char *body_start = strstr(response, "\r\n\r\n");
  if (!body_start) {
    body_start = strstr(response, "\n\n");
    if (body_start)
      body_start += 2;
    else {
      log_error("[ipdetect] no header end found");
      goto out;
    }
  } else {
    body_start += 4;
  }

  size_t body_len = total - (body_start - response);
  if (body_len == 0) {
    log_error("[ipdetect] empty body");
    goto out;
  }
  if (body_len >= out_len)
    body_len = out_len - 1;
  memcpy(out, body_start, body_len);
  out[body_len] = '\0';
  ret           = 0;

out:
  if (sock >= 0)
    close(sock);
  return ret;
}

int detect_public_ip(const char *url, const char *ip_version, char *out, size_t out_len) {
  int err;

  if (!out || out_len == 0) {
    return -1;
  }

  out[0] = '\0';

  /* 解析 URL，获取 host、port、path */
  char host[128] = TUMGRD_DEFAULT_IP_CHECK_HOST;
  int  port      = TUMGRD_DEFAULT_IP_CHECK_PORT;
  char path[256] = TUMGRD_DEFAULT_IP_CHECK_PATH;

  if (url && url[0] != '\0') {
    if (parse_url_host_path(url, host, sizeof(host), &port, path, sizeof(path)) != 0)
      return -1; /* URL 非法则直接失败，不静默回退 */
  }

  /*
   * 如果是 IPv6 请求且检测目标就是默认服务（url 为空或解析后 host 为默认 host，
   * 容忍尾斜杠/大小写/显式默认端口等变体），
   * 优先使用本地连接探测方法（无需外部 HTTP 服务）
   */
  int family = ip_family_from_version(ip_version);
  if (family == 6 && streqcase(host, TUMGRD_DEFAULT_IP_CHECK_HOST)) {
    err = detect_ipv6_wan_by_connect("ipv6.baidu.com", 80, out, out_len);
    if (err == 0) {
      return 0;
    }
    log_info("[ipdetect] IPv6 connect method failed, fallback to HTTP check");
  }

  /* 使用内部 HTTP 请求 */
  {
    char buf[IPDETECT_RESPONSE_MAX];
    err = http_get_with_mark(host, port, path, buf, sizeof(buf));
    if (err == 0 && extract_ip(buf, ip_version, out, out_len) == 0) {
      return 0;
    }
  }

  log_error("[ipdetect] failed host=%s port=%d path=%s ip_version=%s", host, port, path, ip_version ? ip_version : "");
  return -1;
}

// vim: set sw=2 ts=2 et:
