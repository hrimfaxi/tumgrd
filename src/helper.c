#include "helper.h"
#include "db.h"
#include "log.h"
#include "try.h"

#ifdef TUMGRD_UCI_ENABLED
#include <uci.h>
#endif

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static int parse_u32(const char *input, uint32_t *out_u32) {
  char         *endptr = NULL;
  unsigned long ulong_val;

  errno     = 0; // 复位errno： strtoul函数本身不保证成功时设置errno=0
  ulong_val = strtoul(input, &endptr, 0);
  if (endptr == input || *endptr || errno == ERANGE || ulong_val > UINT32_MAX) {
    // log_error("Invalid u32: %s", input);
    return -EINVAL;
  }

  *out_u32 = (typeof(*out_u32)) ulong_val;
  return 0;
}

int parse_interval(const char *input, uint32_t *out_interval) {
  int err = parse_u32(input, out_interval);

  if (err || *out_interval < 10 || *out_interval > 3600) {
    log_error("Invalid interval: %s", input);
    return -EINVAL;
  }

  return 0;
}

int parse_lifetime(const char *input, int64_t *out) {
  if (!input || !out)
    return -EINVAL;

  char *endptr  = NULL;
  errno         = 0;
  long long val = strtoll(input, &endptr, 0);
  if (endptr == input || *endptr || errno == ERANGE) {
    log_error("Invalid lifetime: %s", input);
    return -EINVAL;
  }

  if (val != 0 && val < TUMGRD_LIFETIME_MIN) {
    log_error("Lifetime must be 0 (disabled) or >= %d seconds: %s", TUMGRD_LIFETIME_MIN, input);
    return -EINVAL;
  }

  if (val > TUMGRD_LIFETIME_MAX) {
    log_error("Lifetime too large (max %d): %s", TUMGRD_LIFETIME_MAX, input);
    return -EINVAL;
  }

  *out = (int64_t) val;
  return 0;
}

bool streqcase(const char *a, const char *b) {
  if (a == b)
    return true;
  if (!a || !b)
    return false;
  return strcasecmp(a, b) == 0;
}

bool streq(const char *a, const char *b) {
  if (a == b)
    return true;
  if (!a || !b)
    return false;
  return strcmp(a, b) == 0;
}

void trim_inplace(char *s) {
  char *start;
  char *end;

  if (!s || s[0] == '\0') {
    return;
  }

  start = s;
  while (*start && isspace((unsigned char) *start)) {
    start++;
  }

  if (start != s) {
    memmove(s, start, strlen(start) + 1);
  }

  end = s + strlen(s);
  while (end > s && isspace((unsigned char) end[-1])) {
    end--;
  }
  *end = '\0';
}

void log_trimmed(const char *tag, const char *script) {
  if (!script) {
    log_info("%s: (null)", tag);
    return;
  }

  char *tmp = strdup(script);

  if (!tmp) {
    log_error("%s: strdup failed", tag);
    return;
  }

  trim_inplace(tmp);
  log_info("%s: %s", tag, tmp);
  free(tmp);
}

void copy_string(char *dst, size_t dst_len, const char *src) {
  if (!dst || dst_len == 0) {
    return;
  }

  if (!src) {
    dst[0] = '\0';
    return;
  }

  snprintf(dst, dst_len, "%s", src);
}

const char *nonempty_or_default(const char *input, const char *def_str) {
  if (!input || input[0] == '\0') {
    return def_str;
  }
  return input;
}

const char *nonempty_or_null(const char *input) {
  return nonempty_or_default(input, NULL);
}

static int _mkdir_p(const char *dir, mode_t mode) {
  char   tmp[PATH_MAX];
  size_t len;
  char  *p;

  if (!dir || dir[0] == '\0') {
    errno = EINVAL;
    return -1;
  }

  len = strlen(dir);
  if (len >= sizeof(tmp)) {
    errno = ENAMETOOLONG;
    return -1;
  }

  copy_string(tmp, sizeof(tmp), dir);

  if (tmp[len - 1] == '/') {
    tmp[len - 1] = '\0';
  }

  for (p = tmp + 1; *p; p++) {
    if (*p == '/') {
      *p = '\0';
      if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
        return -1;
      }
      *p = '/';
    }
  }

  if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
    return -1;
  }

  return 0;
}

int ensure_parent_dir(const char *path) {
  char  dir[PATH_MAX];
  char *slash;

  if (!path || path[0] == '\0') {
    errno = EINVAL;
    return -1;
  }

  if (strlen(path) >= sizeof(dir)) {
    errno = ENAMETOOLONG;
    return -1;
  }

  copy_string(dir, sizeof(dir), path);

  slash = strrchr(dir, '/');
  if (!slash) {
    return 0;
  }

  if (slash == dir) {
    return 0;
  }

  *slash = '\0';

  return _mkdir_p(dir, 0755);
}

int check_wan_interface(const char *ifname, bool *is_wan) {
#ifdef TUMGRD_UCI_ENABLED
  struct uci_context *ctx     = NULL;
  struct uci_ptr      ptr     = {};
  char                query[] = "network.wan.device";
  int                 err     = 0;

  if (!ifname || !is_wan) {
    return -EINVAL;
  }

  *is_wan = false;

  /* ubus 的 network.interface 事件带的是逻辑接口名：WAN 段固定叫 wan，IPv6 伴生段
   * 叫 wan6 / wan_6，这几个名字直接认。只比 device 会漏掉 VLAN 或以太网直连做 WAN
   * 的配置（device 是 wan.100、eth1 之类），而 PPPoE 和 wan6 段常常根本没有 device。 */
  if (streq(ifname, "wan") || streq(ifname, "wan6") || streq(ifname, "wan_6")) {
    *is_wan = true;
    return 0;
  }

  ctx = try2_p(uci_alloc_context());

  /* 查不到 device 不是错误，只说明这个逻辑名不是 WAN */
  if (uci_lookup_ptr(ctx, &ptr, query, true) != UCI_OK) {
    goto err_cleanup;
  }

  if (ptr.o && ptr.o->type == UCI_TYPE_STRING) {
    *is_wan = streq(ptr.o->v.string, ifname);
  } else if (ptr.o && ptr.o->type == UCI_TYPE_LIST) {
    struct uci_element *e;

    uci_foreach_element(&ptr.o->v.list, e) {
      if (streq(e->name, ifname)) {
        *is_wan = true;
        break;
      }
    }
  }

err_cleanup:
  if (ctx) {
    uci_free_context(ctx);
    ctx = NULL;
  }

  return err;
#else
  (void) ifname;
  (void) is_wan;
  return -ENOSYS; /* 未编译 UCI：无法判断哪个接口是 WAN */
#endif
}

bool is_safe_id(const char *s) {
  if (!s || s[0] == '\0')
    return false;
  for (const char *p = s; *p; p++) {
    unsigned char c = (unsigned char) *p;
    if (c < 0x20 || c == 0x7f || c == ' ')
      return false;
  }
  return true;
}

int generate_random_hex_key(char *out, size_t out_size, size_t key_bytes) {
  if (!out || out_size < key_bytes * 2 + 1)
    return -1;
  if (key_bytes < 16 || key_bytes > 64)
    return -1; // 按题目要求：16~64 字节

  unsigned char buf[64]; // 最大 64 字节
  int           fd = open("/dev/urandom", O_RDONLY);
  if (fd < 0)
    return -1;

  size_t total = 0;
  while (total < key_bytes) {
    ssize_t n = read(fd, buf + total, key_bytes - total);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      close(fd);
      return -1;
    }
    total += (size_t) n;
  }
  close(fd);

  for (size_t i = 0; i < key_bytes; i++) {
    sprintf(out + i * 2, "%02x", buf[i]);
  }
  out[key_bytes * 2] = '\0';
  return 0;
}

// vim: set sw=2 ts=2 et:
