/* db.c 的增删改查与轮换状态机守卫。跑法见 tests/run.sh。 */
#include "db.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

#define CHECK(cond)                                                                                                            \
  do {                                                                                                                         \
    if (!(cond)) {                                                                                                             \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                                 \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

#define KEY "h1"
#define PORT 14801

static void make_node(struct tumgrd_node *n, const char *uid, const char *xor_key) {
  memset(n, 0, sizeof(*n));
  snprintf(n->uid, sizeof(n->uid), "%s", uid);
  snprintf(n->server_host, sizeof(n->server_host), "%s", KEY);
  n->server_port = PORT;
  n->client_port = 1443;
  snprintf(n->psk, sizeof(n->psk), "psk-value");
  snprintf(n->ip_version, sizeof(n->ip_version), "ipv4");
  n->has_memlimit = 1;
  n->memlimit     = 99;
  n->created_at   = 500;
  n->last_updated = 1000;
  if (xor_key) {
    snprintf(n->xor_key, sizeof(n->xor_key), "%s", xor_key);
  }
}

static void test_crud(struct tumgrd_db *db) {
  struct tumgrd_node n, out;
  struct tumgrd_node *list = NULL;
  size_t              count = 0;

  make_node(&n, "u1", NULL);
  CHECK(tumgrd_db_upsert_node(db, &n, true) == 0);

  CHECK(tumgrd_db_get_node(db, KEY, PORT, "u1", "ipv4", &out) == 0);
  CHECK(strcmp(out.psk, "psk-value") == 0);
  CHECK(out.has_memlimit == 1);
  CHECK(out.memlimit == 99);
  CHECK(strcmp(out.status, "active") == 0);
  CHECK(tumgrd_db_get_node(db, KEY, PORT, "nope", "ipv4", &out) == 1);

  CHECK(tumgrd_db_update_runtime(db, KEY, PORT, "u1", "ipv4", "9.9.9.9", "error", 111) == 0);
  CHECK(tumgrd_db_get_node(db, KEY, PORT, "u1", "ipv4", &out) == 0);
  CHECK(strcmp(out.current_ip, "9.9.9.9") == 0);
  CHECK(strcmp(out.status, "error") == 0);
  CHECK(out.last_updated == 111);

  /* 节点不存在时 update_runtime 只告警，不算失败（reconcile 期间可能刚被注销） */
  CHECK(tumgrd_db_update_runtime(db, "x", 1, "u1", "ipv4", "1.1.1.1", "active", 1) == 0);
  /* 其余 UPDATE 要求恰好命中 1 行 */
  CHECK(tumgrd_db_update_applied(db, "x", 1, "u1", "ipv4", 222) == -1);

  CHECK(tumgrd_db_list_nodes(db, &list, &count) == 0);
  CHECK(count == 1);
  tumgrd_db_free_nodes(list);

  CHECK(tumgrd_db_delete_node(db, KEY, PORT, "u1", "ipv4") == 0);
  CHECK(tumgrd_db_delete_node(db, KEY, PORT, "u1", "ipv4") == 1);
}

static void test_rotation(struct tumgrd_db *db) {
  struct tumgrd_node n, out;

  make_node(&n, "r1", "old-key");
  CHECK(tumgrd_db_upsert_node(db, &n, true) == 0);

  CHECK(tumgrd_db_begin_rotation(db, KEY, PORT, "r1", "ipv4", "key-one", TUMGRD_ROTATION_PENDING_REMOTE, 333) == 0);
  CHECK(tumgrd_db_get_node(db, KEY, PORT, "r1", "ipv4", &out) == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_PENDING_REMOTE);
  CHECK(strcmp(out.xor_key, "key-one") == 0);
  CHECK(strcmp(out.xor_key_pending, "key-one") == 0);
  CHECK(out.last_updated == 333);
  /* 守卫：轮换已在进行中，不能再来一次 */
  CHECK(tumgrd_db_begin_rotation(db, KEY, PORT, "r1", "ipv4", "key-two", TUMGRD_ROTATION_PENDING_REMOTE, 334) == -1);

  CHECK(tumgrd_db_update_rotation_state(db, KEY, PORT, "r1", "ipv4", TUMGRD_ROTATION_PENDING_LOCAL_RECOVERY) == 0);
  CHECK(tumgrd_db_get_node(db, KEY, PORT, "r1", "ipv4", &out) == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_PENDING_LOCAL_RECOVERY);
  /* 只能转向 pending 状态 */
  CHECK(tumgrd_db_update_rotation_state(db, KEY, PORT, "r1", "ipv4", TUMGRD_ROTATION_NONE) == -1);

  CHECK(tumgrd_db_replace_rotation(db, KEY, PORT, "r1", "ipv4", "key-three", 444) == 0);
  CHECK(tumgrd_db_get_node(db, KEY, PORT, "r1", "ipv4", &out) == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_PENDING_REMOTE);
  CHECK(strcmp(out.xor_key, "key-three") == 0);

  CHECK(tumgrd_db_complete_rotation(db, KEY, PORT, "r1", "ipv4", 555) == 0);
  CHECK(tumgrd_db_get_node(db, KEY, PORT, "r1", "ipv4", &out) == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_NONE);
  CHECK(out.xor_key_pending[0] == '\0');
  CHECK(out.last_applied_at == 555);
  CHECK(strcmp(out.xor_key, "key-three") == 0);
  /* 已经没有进行中的轮换 */
  CHECK(tumgrd_db_complete_rotation(db, KEY, PORT, "r1", "ipv4", 556) == -1);

  CHECK(tumgrd_db_clear_rotation(db, KEY, PORT, "r1", "ipv4") == 0);
  CHECK(tumgrd_db_clear_rotation(db, "x", 1, "r1", "ipv4") == -1);
}

int main(void) {
  struct tumgrd_db db;
  char            path[] = "/tmp/tumgrd-test-db-XXXXXX";
  int             fd;

  log_verbosity = -1; /* 测试时不打日志 */

  fd = mkstemp(path);
  if (fd < 0) {
    perror("mkstemp");
    return 1;
  }
  close(fd);
  unlink(path);

  if (tumgrd_db_open(&db, path) != 0 || tumgrd_db_init_schema(&db) != 0) {
    printf("  FAIL: cannot open test db\n");
    return 1;
  }

  printf("db: crud\n");
  test_crud(&db);
  printf("db: rotation state machine\n");
  test_rotation(&db);

  tumgrd_db_close(&db);
  unlink(path);

  printf("%s (%d failure(s))\n", failures ? "FAILED" : "ok", failures);
  return failures ? 1 : 0;
}
