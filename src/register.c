#include "register.h"
#include "helper.h"
#include "ipdetect.h"
#include "log.h"

#include <stdio.h>
#include <string.h>

int tumgrd_normalize_ip_version(const char *in, char *out, size_t out_len) {
  if (!out || out_len == 0)
    return -1;
  out[0] = '\0';

  if (!in || in[0] == '\0')
    return 0;

  if (streqcase(in, "4") || streqcase(in, "-4") || streqcase(in, "ipv4")) {
    copy_string(out, out_len, "ipv4");
    return 0;
  }

  if (streqcase(in, "6") || streqcase(in, "-6") || streqcase(in, "ipv6")) {
    copy_string(out, out_len, "ipv6");
    return 0;
  }

  return -1;
}

int tumgrd_register_merge(const struct tumgrd_register_request *req, const struct tumgrd_node *old_node, bool enable_xor,
                          int64_t default_lifetime, int64_t now, struct tumgrd_node *out, bool *set_lifetime) {
  struct tumgrd_node node;
  const char        *ip_version;
  bool               is_new;

  if (!req || !out || !set_lifetime) {
    return TUMGRD_REGISTER_ERROR;
  }

  *set_lifetime = false;

  if (!req->uid || !req->server_host || !req->psk) {
    return TUMGRD_REGISTER_INVALID;
  }

  if (!is_safe_id(req->uid)) {
    log_error("[register] uid contains invalid characters: %s", req->uid);
    return TUMGRD_REGISTER_INVALID;
  }

  /* 存不下就会被 snprintf 悄悄截断：截断后的 uid 注销时找不到，截断后的 psk 不是设的密码 */
  if (strlen(req->uid) >= sizeof(node.uid)) {
    log_error("[register] uid too long: %zu bytes (max %zu)", strlen(req->uid), sizeof(node.uid) - 1);
    return TUMGRD_REGISTER_INVALID;
  }

  if (!is_safe_id(req->server_host)) {
    /* 控制字符会跑进日志和 tumgr 的表格（内嵌换行会破坏列对齐），主机名里也没有空格。
     * 值本身就是不可信的，日志里不打印它，只记 uid（已通过 is_safe_id 校验） */
    log_error("[register] server_host for uid=%s contains control characters or spaces", req->uid);
    return TUMGRD_REGISTER_INVALID;
  }

  if (strlen(req->server_host) >= sizeof(node.server_host)) {
    log_error("[register] server_host too long: %zu bytes (max %zu)", strlen(req->server_host), sizeof(node.server_host) - 1);
    return TUMGRD_REGISTER_INVALID;
  }

  if (strlen(req->psk) >= sizeof(node.psk)) {
    log_error("[register] psk too long: %zu bytes (max %zu)", strlen(req->psk), sizeof(node.psk) - 1);
    return TUMGRD_REGISTER_INVALID;
  }

  if (req->description && strlen(req->description) >= sizeof(node.description)) {
    log_error("[register] description too long: %zu bytes (max %zu)", strlen(req->description), sizeof(node.description) - 1);
    return TUMGRD_REGISTER_INVALID;
  }

  if (req->client_comment && strlen(req->client_comment) >= sizeof(node.client_comment)) {
    log_error("[register] client_comment too long: %zu bytes (max %zu)", strlen(req->client_comment),
              sizeof(node.client_comment) - 1);
    return TUMGRD_REGISTER_INVALID;
  }

  if (req->server_port <= 0 || req->server_port > 65535) {
    log_error("[register] invalid server_port: %d", req->server_port);
    return TUMGRD_REGISTER_INVALID;
  }
  if (req->client_port <= 0 || req->client_port > 65535) {
    log_error("[register] invalid client_port: %d", req->client_port);
    return TUMGRD_REGISTER_INVALID;
  }

  /* req->ip_version 约定是归一化过的值（ubus 侧要用它做主键查库），这里只确认它
   * 确实是规范值之一，不再做一次别名转换 */
  ip_version = req->ip_version ? req->ip_version : "";
  if (ip_version[0] != '\0' && !streq(ip_version, "ipv4") && !streq(ip_version, "ipv6")) {
    log_error("[register] invalid ip_version: %s", ip_version);
    return TUMGRD_REGISTER_INVALID;
  }

  if (old_node) {
    node   = *old_node;
    is_new = false;
  } else {
    memset(&node, 0, sizeof(node));
    is_new               = true;
    *set_lifetime        = true;
    node.lifetime        = default_lifetime;
    node.last_applied_at = (now >= TUMGRD_MIN_SANE_TIME) ? now : 0;
  }

  snprintf(node.uid, sizeof(node.uid), "%s", req->uid);
  snprintf(node.server_host, sizeof(node.server_host), "%s", req->server_host);
  node.server_port = req->server_port;
  node.client_port = req->client_port;
  snprintf(node.psk, sizeof(node.psk), "%s", req->psk);

  /* 新建且启用 XOR：随机生成密钥，请求里已经给了密钥就不用生成。
   * 更新时保留旧密钥（已随 old_node 复制过来） */
  if (is_new && enable_xor && !req->xor_key) {
    if (generate_random_hex_key(node.xor_key, sizeof(node.xor_key), 64) != 0) {
      log_error("Failed to generate XOR key for node %s", node.uid);
      return TUMGRD_REGISTER_ERROR;
    }
    log_info("Generated XOR key for node %s", node.uid);
  }

  if (req->description) {
    snprintf(node.description, sizeof(node.description), "%s", req->description);
  }

  if (req->client_comment) {
    snprintf(node.client_comment, sizeof(node.client_comment), "%s", req->client_comment);
  }

  if (req->has_memlimit) {
    /* 负数不是"清除"：0 才是。负数只可能来自越界转换，当非法值拒掉 */
    if (req->memlimit < 0) {
      log_error("[register] invalid memlimit: %d", req->memlimit);
      return TUMGRD_REGISTER_INVALID;
    }
    node.has_memlimit = req->memlimit > 0;
    node.memlimit     = req->memlimit;
  }

  if (req->ip_check_url) {
    /* 存不下就会被截断成另一个 URL，检测永远失败 */
    if (strlen(req->ip_check_url) >= sizeof(node.ip_check_url)) {
      log_error("[register] ip_check_url too long: %zu bytes (max %zu)", strlen(req->ip_check_url),
                sizeof(node.ip_check_url) - 1);
      return TUMGRD_REGISTER_INVALID;
    }
    if (ipdetect_check_url(req->ip_check_url) != 0) {
      return TUMGRD_REGISTER_INVALID;
    }
    snprintf(node.ip_check_url, sizeof(node.ip_check_url), "%s", req->ip_check_url);
  }

  snprintf(node.ip_version, sizeof(node.ip_version), "%s", ip_version);

  if (req->xor_key) {
    if (!is_safe_id(req->xor_key)) {
      log_error("[register] xor_key contains invalid characters");
      return TUMGRD_REGISTER_INVALID;
    }
    if (strlen(req->xor_key) >= sizeof(node.xor_key)) {
      log_error("[register] xor_key too long: %zu bytes (max %zu)", strlen(req->xor_key), sizeof(node.xor_key) - 1);
      return TUMGRD_REGISTER_INVALID;
    }
    if (node.rotation_state != TUMGRD_ROTATION_NONE) {
      log_error("[register] cannot override xor while rotation is in progress uid=%s rotation_state=%d", node.uid,
                node.rotation_state);
      return TUMGRD_REGISTER_INVALID;
    }
    log_info("Override XOR key for node %s", node.uid);
    snprintf(node.xor_key, sizeof(node.xor_key), "%s", req->xor_key);
  }

  if (req->has_lifetime) {
    *set_lifetime = true;
    if (req->lifetime != 0 && req->lifetime < TUMGRD_LIFETIME_MIN) {
      log_error("[register] lifetime must be 0 (disabled) or >= %d: %lld", TUMGRD_LIFETIME_MIN, (long long) req->lifetime);
      return TUMGRD_REGISTER_INVALID;
    }
    if (req->lifetime > TUMGRD_LIFETIME_MAX) {
      log_error("[register] lifetime too large (max %d): %lld", TUMGRD_LIFETIME_MAX, (long long) req->lifetime);
      return TUMGRD_REGISTER_INVALID;
    }
    node.lifetime = req->lifetime;
  }

  *out = node;
  return TUMGRD_REGISTER_OK;
}

// vim: set sw=2 ts=2 et:
