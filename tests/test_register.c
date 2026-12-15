/* register 的请求合并与校验（src/register.c）。
 *
 * handle_register 在真机上要做 blobmsg 解析 + 查库 + reconcile，没法在开发机上跑；
 * 这里测的是它中间那段最容易悄悄丢数据的逻辑：更新时没带的字段要保留旧值、
 * memlimit:0 要清掉上限、轮换期间不许覆盖 xor、超长字段必须报错而不是截断。 */
#include "log.h"
#include "register.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                                                                            \
  do {                                                                                                                         \
    if (!(cond)) {                                                                                                             \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                                 \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

#define NOW 1700000000

static void base_req(struct tumgrd_register_request *r) {
  memset(r, 0, sizeof(*r));
  r->uid         = "u1";
  r->server_host = "h1";
  r->server_port = 14801;
  r->client_port = 1443;
  r->psk         = "psk-value";
}

static int is_hex(const char *s) {
  size_t i;

  if (s[0] == '\0') {
    return 0;
  }
  for (i = 0; s[i] != '\0'; i++) {
    if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) {
      return 0;
    }
  }
  return 1;
}

static void test_create(void) {
  struct tumgrd_register_request req;
  struct tumgrd_node            out = {0};
  bool                          set_lifetime = false;

  printf("register: create\n");
  base_req(&req);
  CHECK(tumgrd_register_merge(&req, NULL, false, 3600, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(set_lifetime);
  CHECK(strcmp(out.uid, "u1") == 0);
  CHECK(strcmp(out.server_host, "h1") == 0);
  CHECK(out.server_port == 14801);
  CHECK(out.client_port == 1443);
  CHECK(strcmp(out.psk, "psk-value") == 0);
  CHECK(strcmp(out.ip_version, "") == 0); /* 没给 ip_version = 自动 */
  CHECK(out.lifetime == 3600);            /* 新建时取 default_lifetime */
  CHECK(out.last_applied_at == NOW);
  CHECK(out.xor_key[0] == '\0');

  /* 新建且开了 XOR：自动生成 64 字节的 hex 密钥 */
  base_req(&req);
  CHECK(tumgrd_register_merge(&req, NULL, true, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(strlen(out.xor_key) == 128);
  CHECK(is_hex(out.xor_key));

  /* 显式传 xor 时以请求为准 */
  base_req(&req);
  req.xor_key = "my-own-key";
  CHECK(tumgrd_register_merge(&req, NULL, true, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(strcmp(out.xor_key, "my-own-key") == 0);

  /* ip_version 传进来的约定已是规范值 */
  base_req(&req);
  req.ip_version = "ipv4";
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(strcmp(out.ip_version, "ipv4") == 0);
  base_req(&req);
  req.ip_version = "ipv6";
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(strcmp(out.ip_version, "ipv6") == 0);
}

/* 各种写法到规范值的转换在归一化函数里，不经过 merge */
static void test_normalize_ip_version(void) {
  char out[16];

  printf("register: ip_version normalisation\n");
  CHECK(tumgrd_normalize_ip_version(NULL, out, sizeof(out)) == 0 && out[0] == '\0');
  CHECK(tumgrd_normalize_ip_version("", out, sizeof(out)) == 0 && out[0] == '\0');
  CHECK(tumgrd_normalize_ip_version("4", out, sizeof(out)) == 0 && strcmp(out, "ipv4") == 0);
  CHECK(tumgrd_normalize_ip_version("-4", out, sizeof(out)) == 0 && strcmp(out, "ipv4") == 0);
  CHECK(tumgrd_normalize_ip_version("IPv4", out, sizeof(out)) == 0 && strcmp(out, "ipv4") == 0);
  CHECK(tumgrd_normalize_ip_version("6", out, sizeof(out)) == 0 && strcmp(out, "ipv6") == 0);
  CHECK(tumgrd_normalize_ip_version("-6", out, sizeof(out)) == 0 && strcmp(out, "ipv6") == 0);
  CHECK(tumgrd_normalize_ip_version("ipv6", out, sizeof(out)) == 0 && strcmp(out, "ipv6") == 0);
  CHECK(tumgrd_normalize_ip_version("auto", out, sizeof(out)) == -1);
}

static void test_update_keeps_old_fields(void) {
  struct tumgrd_register_request req;
  struct tumgrd_node            old;
  struct tumgrd_node            out = {0};
  bool                          set_lifetime = false;

  printf("register: update keeps what the request omits\n");
  memset(&old, 0, sizeof(old));
  snprintf(old.uid, sizeof(old.uid), "u1");
  snprintf(old.server_host, sizeof(old.server_host), "h1");
  snprintf(old.psk, sizeof(old.psk), "old-psk");
  snprintf(old.description, sizeof(old.description), "old description");
  snprintf(old.client_comment, sizeof(old.client_comment), "old comment");
  snprintf(old.ip_check_url, sizeof(old.ip_check_url), "http://192.0.2.1/ip");
  snprintf(old.xor_key, sizeof(old.xor_key), "old-xor");
  old.server_port   = 14801;
  old.client_port   = 1443;
  old.has_memlimit  = 1;
  old.memlimit      = 1024;
  old.lifetime      = 600;
  old.last_applied_at = 12345;
  old.rotation_state  = TUMGRD_ROTATION_NONE;

  base_req(&req);
  req.psk        = "new-psk";
  req.client_port = 1444;
  CHECK(tumgrd_register_merge(&req, &old, true, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(!set_lifetime); /* 请求里没带 lifetime，就不去动生命周期 */
  CHECK(strcmp(out.psk, "new-psk") == 0);
  CHECK(out.client_port == 1444);
  CHECK(strcmp(out.description, "old description") == 0);
  CHECK(strcmp(out.client_comment, "old comment") == 0);
  CHECK(strcmp(out.ip_check_url, "http://192.0.2.1/ip") == 0);
  CHECK(strcmp(out.xor_key, "old-xor") == 0); /* 更新不该重新生成密钥 */
  CHECK(out.has_memlimit == 1 && out.memlimit == 1024);
  CHECK(out.lifetime == 600);
  CHECK(out.last_applied_at == 12345);

  /* 负数 memlimit 是非法输入，不是"清除上限"（0 才是） */
  base_req(&req);
  req.has_memlimit = true;
  req.memlimit     = -1;
  CHECK(tumgrd_register_merge(&req, &old, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  /* memlimit: 0 是"清掉上限"，不是"没带这个字段" */
  base_req(&req);
  req.has_memlimit = true;
  req.memlimit     = 0;
  CHECK(tumgrd_register_merge(&req, &old, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(out.has_memlimit == 0);
  CHECK(out.memlimit == 0);

  base_req(&req);
  req.has_memlimit = true;
  req.memlimit     = 8192;
  CHECK(tumgrd_register_merge(&req, &old, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(out.has_memlimit == 1);
  CHECK(out.memlimit == 8192);

  /* 显式给了 description 就覆盖 */
  base_req(&req);
  req.description    = "new description";
  req.client_comment = "";
  CHECK(tumgrd_register_merge(&req, &old, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(strcmp(out.description, "new description") == 0);
  CHECK(out.client_comment[0] == '\0');

  /* 更新时给 lifetime 也要带上 set_lifetime */
  base_req(&req);
  req.has_lifetime = true;
  req.lifetime     = 120;
  CHECK(tumgrd_register_merge(&req, &old, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(set_lifetime);
  CHECK(out.lifetime == 120);
}

static void test_xor_override_and_rotation(void) {
  struct tumgrd_register_request req;
  struct tumgrd_node            old;
  struct tumgrd_node            out = {0};
  bool                          set_lifetime = false;

  printf("register: xor override is refused during rotation\n");
  memset(&old, 0, sizeof(old));
  snprintf(old.uid, sizeof(old.uid), "u1");
  snprintf(old.server_host, sizeof(old.server_host), "h1");
  snprintf(old.psk, sizeof(old.psk), "psk-value");
  snprintf(old.xor_key, sizeof(old.xor_key), "old-xor");
  old.server_port    = 14801;
  old.client_port    = 1443;
  old.rotation_state = TUMGRD_ROTATION_PENDING_REMOTE;

  base_req(&req);
  req.xor_key = "new-xor";
  CHECK(tumgrd_register_merge(&req, &old, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  old.rotation_state = TUMGRD_ROTATION_NONE;
  CHECK(tumgrd_register_merge(&req, &old, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(strcmp(out.xor_key, "new-xor") == 0);

  /* xor 里不能有控制字符/空格 */
  req.xor_key = "bad key";
  CHECK(tumgrd_register_merge(&req, &old, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
}

static void test_invalid_arguments(void) {
  struct tumgrd_register_request req;
  struct tumgrd_node            out = {0};
  bool                          set_lifetime = false;
  char                          big[512];
  char                          bad[64];

  printf("register: invalid arguments\n");

  base_req(&req);
  req.uid = NULL;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  base_req(&req);
  req.psk = NULL;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  /* 控制字符（会破坏日志和 tumgr 的表格对齐） */
  base_req(&req);
  snprintf(bad, sizeof(bad), "u1\nnewline");
  req.uid = bad;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  base_req(&req);
  snprintf(bad, sizeof(bad), "h1\tspace");
  req.server_host = bad;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  /* 超长字段：必须报错，不能悄悄截断成另一个 uid/psk */
  memset(big, 'u', sizeof(big));
  big[127] = '\0';
  base_req(&req);
  req.uid = big; /* 127 字节刚好放得下 */
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  big[127] = 'u';
  big[128] = '\0';
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  memset(big, 'h', sizeof(big));
  big[255] = '\0';
  base_req(&req);
  req.server_host = big;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  big[255] = 'h';
  big[256] = '\0';
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  memset(big, 'p', sizeof(big));
  big[255] = '\0';
  base_req(&req);
  req.psk = big;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  big[255] = 'p';
  big[256] = '\0';
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  /* 端口范围 */
  base_req(&req);
  req.server_port = 0;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  base_req(&req);
  req.server_port = 65536;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  base_req(&req);
  req.client_port = 0;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  /* ip_version 只接受规范值：别名要先过归一化函数，没归一化的别名在这里是非法值 */
  base_req(&req);
  req.ip_version = "auto";
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  base_req(&req);
  req.ip_version = "4";
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  /* ip_check_url：https 不支持，超长不收 */
  base_req(&req);
  req.ip_check_url = "https://ip.example.com/";
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  {
    char url[300];

    memcpy(url, "http://", 7);
    memset(url + 7, 'x', sizeof(url) - 7);
    url[sizeof(url) - 1] = '\0';
    base_req(&req);
    req.ip_check_url = url;
    CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  }
  base_req(&req);
  req.ip_check_url = "http://192.0.2.1/ip";
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(strcmp(out.ip_check_url, "http://192.0.2.1/ip") == 0);

  /* lifetime：0 表示关闭，其余必须 >= 60 且 <= INT32_MAX */
  base_req(&req);
  req.has_lifetime = true;
  req.lifetime     = 30;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  base_req(&req);
  req.has_lifetime = true;
  req.lifetime     = 0;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(set_lifetime);
  CHECK(out.lifetime == 0);
  base_req(&req);
  req.has_lifetime = true;
  req.lifetime     = (int64_t) TUMGRD_LIFETIME_MAX + 1;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
  base_req(&req);
  req.has_lifetime = true;
  req.lifetime     = 60;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  CHECK(out.lifetime == 60);
}

/* 其余会落库的字符串同样不能悄悄截断：截断后的备注/密钥和提交的不是一个东西 */
static void test_string_lengths(void) {
  struct tumgrd_register_request req;
  struct tumgrd_node            out = {0};
  bool                          set_lifetime = false;
  char                          big[600];

  printf("register: description, comment and xor lengths\n");

  memset(big, 'd', sizeof(big));
  big[255] = '\0';
  base_req(&req);
  req.description = big;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  big[255] = 'd';
  big[256] = '\0';
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  memset(big, 'c', sizeof(big));
  big[255] = '\0';
  base_req(&req);
  req.client_comment = big;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  big[255] = 'c';
  big[256] = '\0';
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);

  memset(big, 'a', sizeof(big)); /* 合法的 hex 字符 */
  big[128] = '\0';
  base_req(&req);
  req.xor_key = big;
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_OK);
  big[128] = 'a';
  big[129] = '\0';
  CHECK(tumgrd_register_merge(&req, NULL, false, 0, NOW, &out, &set_lifetime) == TUMGRD_REGISTER_INVALID);
}

int main(void) {
  log_verbosity = -1;

  test_normalize_ip_version();
  test_create();
  test_update_keeps_old_fields();
  test_xor_override_and_rotation();
  test_invalid_arguments();
  test_string_lengths();

  printf("%s (%d failure(s))\n", failures ? "FAILED" : "ok", failures);
  return failures ? 1 : 0;
}

// vim: set sw=2 ts=2 et:
