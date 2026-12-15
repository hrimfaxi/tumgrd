/* db.c 的增删改查与轮换状态机守卫。跑法见 tests/run.sh。 */
#include "db.h"
#include "log.h"
#include "tumgrd.h"

#include <errno.h>
#include <fcntl.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static void remove_db_files(const char *path) {
  char aux[512];

  unlink(path);
  snprintf(aux, sizeof(aux), "%s-wal", path);
  unlink(aux);
  snprintf(aux, sizeof(aux), "%s-shm", path);
  unlink(aux);
}

/* 返回 1 并写出权限；文件不存在返回 0；stat 失败返回 -1（不能把后两种混为一谈） */
static int mode_of(const char *path, mode_t *out) {
  struct stat st;

  if (stat(path, &st) == 0) {
    *out = st.st_mode & 0777;
    return 1;
  }
  if (errno == ENOENT) {
    return 0;
  }
  return -1;
}

/* 库文件（以及存在的 -wal/-shm）必须是 0600 */
static void expect_db_modes(const char *path) {
  static const char *suffixes[] = {"", "-wal", "-shm"};
  size_t             i;

  for (i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
    char   aux[512];
    mode_t mode = 0;
    int    rc;

    snprintf(aux, sizeof(aux), "%s%s", path, suffixes[i]);
    rc = mode_of(aux, &mode);
    /* 主库必须存在；-wal/-shm 可以还没生成（第一次写才建） */
    if (rc < 0 || (i == 0 && rc == 0)) {
      printf("  FAIL: cannot stat required file %s\n", aux);
      failures++;
    } else if (rc > 0 && mode != 0600) {
      printf("  FAIL: %s is %04o, expected 0600\n", aux, (unsigned) mode);
      failures++;
    }
  }
}

/* 库里存着 psk / xor 密钥：库文件和 -wal/-shm 都不能给同机其他用户读 */
static void test_permissions(void) {
  struct tumgrd_db   db;
  struct tumgrd_node n;
  char               path[] = "/tmp/tumgrd-test-db-perm-XXXXXX";
  mode_t             saved;
  int                fd;

  fd = mkstemp(path);
  if (fd < 0) {
    perror("mkstemp");
    failures++;
    return;
  }
  close(fd);
  unlink(path);

  printf("db: file permissions\n");
  saved = umask(0022);
  if (tumgrd_db_open(&db, path) != 0 || tumgrd_db_init_schema(&db) != 0) {
    umask(saved);
    printf("  FAIL: cannot open perm test db\n");
    failures++;
    remove_db_files(path);
    return;
  }
  make_node(&n, "p1", "k");
  CHECK(tumgrd_db_upsert_node(&db, &n, true) == 0);
  umask(saved);

  expect_db_modes(path);
  tumgrd_db_close(&db);
  remove_db_files(path);

  /* 真实的旧库升级：一个 0644 的库，加上它遗留的 0644 -wal/-shm。
   * 用一条独立的连接把库建起来并保持打开，辅助文件才是真实存在的；
   * 只改主库权限不影响这两个文件，所以打开时必须三个一起收紧。 */
  {
    sqlite3 *raw    = NULL;
    char    *errmsg = NULL;
    char     wal[512];
    char     shm[512];
    mode_t   mode = 0;

    if (sqlite3_open(path, &raw) != SQLITE_OK) {
      printf("  FAIL: cannot create the legacy db\n");
      failures++;
      remove_db_files(path);
      return;
    }
    if (sqlite3_exec(raw, "PRAGMA journal_mode=WAL; CREATE TABLE nodes(a); INSERT INTO nodes VALUES(1);", NULL, NULL,
                     &errmsg) != SQLITE_OK) {
      printf("  FAIL: cannot fill the legacy db: %s\n", errmsg ? errmsg : "?");
      sqlite3_free(errmsg);
      sqlite3_close(raw);
      failures++;
      remove_db_files(path);
      return;
    }

    snprintf(wal, sizeof(wal), "%s-wal", path);
    snprintf(shm, sizeof(shm), "%s-shm", path);
    chmod(path, 0644);
    chmod(wal, 0644);
    chmod(shm, 0644);
    /* 三个文件都得真的在，否则这个场景没有测到辅助文件 */
    CHECK(mode_of(path, &mode) == 1 && mode == 0644);
    CHECK(mode_of(wal, &mode) == 1 && mode == 0644);
    CHECK(mode_of(shm, &mode) == 1 && mode == 0644);

    if (tumgrd_db_open(&db, path) != 0) {
      printf("  FAIL: cannot open legacy db\n");
      failures++;
    } else {
      expect_db_modes(path);
      /* 这个场景里三个文件都真实存在，收紧之后也必须仍然存在 */
      CHECK(mode_of(wal, &mode) == 1 && mode == 0600);
      CHECK(mode_of(shm, &mode) == 1 && mode == 0600);
      tumgrd_db_close(&db);
    }
    sqlite3_close(raw);
  }
  remove_db_files(path);
}

/* 老库的 ip_check_url 默认值是裸主机名，读出来必须归一化成完整的默认 URL，否则
 * reconcile 会把它当成自定义 URL，每轮单独探测一次、不再共用探测 */
static void test_legacy_ip_check_url(struct tumgrd_db *db) {
  struct tumgrd_node n, out;

  make_node(&n, "legacy1", NULL);
  n.client_port = 1450;
  snprintf(n.ip_check_url, sizeof(n.ip_check_url), "%s", TUMGRD_DEFAULT_IP_CHECK_HOST);
  CHECK(tumgrd_db_upsert_node(db, &n, true) == 0);
  CHECK(tumgrd_db_get_node(db, KEY, PORT, "legacy1", "ipv4", &out) == 0);
  CHECK(strcmp(out.ip_check_url, TUMGRD_DEFAULT_IP_CHECK_URL) == 0);

  make_node(&n, "custom1", NULL);
  n.client_port = 1451;
  snprintf(n.ip_check_url, sizeof(n.ip_check_url), "http://192.0.2.1/ip");
  CHECK(tumgrd_db_upsert_node(db, &n, true) == 0);
  CHECK(tumgrd_db_get_node(db, KEY, PORT, "custom1", "ipv4", &out) == 0);
  CHECK(strcmp(out.ip_check_url, "http://192.0.2.1/ip") == 0);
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
  printf("db: legacy ip_check_url normalisation\n");
  test_legacy_ip_check_url(&db);
  test_permissions();

  tumgrd_db_close(&db);
  unlink(path);

  printf("%s (%d failure(s))\n", failures ? "FAILED" : "ok", failures);
  return failures ? 1 : 0;
}
