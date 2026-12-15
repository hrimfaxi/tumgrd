/* reconcile 的端到端测试：XOR 轮换状态机、失败恢复、按需重试、一轮内的探测共用。
 *
 * 不需要 ubus，也不需要 OpenWrt：本进程起一个假的 IP 检测 HTTP 服务，PATH 里放假的
 * tuctl_client / ktuctl 脚本，两者都会把调用记录到 $TUMGRD_TEST_LOG，
 * 存在 $TUMGRD_TEST_FAIL 时 tuctl_client 返回失败。
 *
 * 节点不设 ip_check_url，所以走的是"默认 URL 共用一次探测"的路径。默认 URL 由
 * tests/CMakeLists.txt 改成本机的 TEST_PORT（见下方 #define）。 */
#include "db.h"
#include "fake_http.h"
#include "log.h"
#include "reconcile.h"
#include "runner.h"
#include "tumgrd.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures;

#define CHECK(cond)                                                                                                            \
  do {                                                                                                                         \
    if (!(cond)) {                                                                                                             \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                                 \
      failures++;                                                                                                              \
    }                                                                                                                          \
  } while (0)

#define KEY "127.0.0.1"
#define PORT 14801

/* 端口由 tests/CMakeLists.txt 在配置时随机生成并注入（见 TUMGRD_TEST_PORT）：
 * 降低多个 checkout 同时跑测试时争用的概率，不是隔离 */
#ifndef TUMGRD_TEST_PORT
#define TUMGRD_TEST_PORT 18099
#endif
#define TEST_PORT TUMGRD_TEST_PORT

static char  g_dir[256] = "/tmp/tumgrd-test-rc-XXXXXX";
static char  g_log[512];
static char  g_fail[512];
static char  g_count[512];
static char  g_ktuctl_fail[512];
static char  g_chatty[512];
static char  g_pidfile[512];
static pid_t g_server = -1;

/* 设备上不需要，但测试会在 /tmp 里留下一堆文件：逐个删掉再 rmdir */
static void remove_dir(const char *path) {
  DIR           *dir = opendir(path);
  struct dirent *ent;

  if (!dir) {
    return;
  }
  while ((ent = readdir(dir)) != NULL) {
    char victim[512];

    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
      continue;
    }
    snprintf(victim, sizeof(victim), "%s/%s", path, ent->d_name);
    unlink(victim);
  }
  closedir(dir);
  rmdir(path);
}

/* 返回 0 成功、-1 失败：场景运行期间也会调用它创建标记文件，直接退出会绕过
 * fake_http_stop()，留下一个占着测试端口的子进程 */
static int write_exec(const char *path, const char *content) {
  FILE *f = fopen(path, "w");

  if (!f) {
    perror(path);
    return -1;
  }
  fputs(content, f);
  fclose(f);
  chmod(path, 0755);

  return 0;
}

/* 读 /proc/<pid>/stat 的状态字符（R/S/Z/…）。
 * 返回 1 = 存在（*state 是状态字符），0 = 文件不存在，-1 = 读不了/解析不出 */
static int process_state(pid_t pid, char *state) {
  char   path[64];
  char   buf[512];
  char  *end;
  FILE  *f;
  size_t n;

  snprintf(path, sizeof(path), "/proc/%ld/stat", (long) pid);
  f = fopen(path, "r");
  if (!f) {
    return errno == ENOENT ? 0 : -1;
  }
  n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = '\0';

  end = strrchr(buf, ')');
  if (!end || end[1] != ' ' || end[2] == '\0') {
    return -1;
  }
  *state = end[2];
  return 1;
}

/* 活着（僵尸不算）：孙进程被 kill 后等 init 回收期间就是僵尸。
 * /proc 读不了时按"还活着"算，别让断言悄悄通过 */
static int process_running(pid_t pid) {
  char state = 0;
  int  rc    = process_state(pid, &state);

  if (rc < 0) {
    return 1;
  }
  return rc > 0 && state != 'Z';
}

/* SIGKILL 是异步的：等一会儿再判定进程是否不再运行 */
static int wait_process_gone(pid_t pid, int timeout_ms) {
  int waited = 0;

  while (waited < timeout_ms) {
    if (!process_running(pid)) {
      return 1;
    }
    usleep(20000);
    waited += 20;
  }
  return !process_running(pid);
}

/* 直接子进程是本进程的孩子：runner 已经 waitpid 过的话，这里再等只会得到 ECHILD；
 * 还挂在僵尸状态时 waitpid 会把它交出来（等于顺手替 runner 回收了），判失败 */
static int child_reaped(pid_t pid) {
  for (;;) {
    pid_t rc = waitpid(pid, NULL, WNOHANG);

    if (rc == -1) {
      if (errno == EINTR) {
        continue;
      }
      return errno == ECHILD;
    }
    return 0; /* 0 = 还在跑，>0 = 我们收掉了它留下的僵尸 */
  }
}

static int restart_server(const char *body) {
  int port = 0;

  fake_http_stop(g_server);
  g_server = fake_http_start(body, TEST_PORT, &port, g_count);
  if (g_server <= 0) {
    printf("  FAIL: cannot start the fake http server on port %d\n", TEST_PORT);
    return -1;
  }
  if (port != TEST_PORT) {
    printf("  FAIL: fake server got port %d, expected %d\n", port, TEST_PORT);
    return -1;
  }

  return 0;
}

/* 截断计数文件而不是 unlink：假服务进程在启动时就打开了它，删掉路径后它会继续往
 * 已删除的 inode 里写 */
static void count_reset(void) {
  FILE *f = fopen(g_count, "w");

  if (f) {
    fclose(f);
  }
}

static void log_reset(void) {
  FILE *f = fopen(g_log, "w");

  if (f) {
    fclose(f);
  }
}

static int log_has(const char *needle) {
  char   buf[8192];
  size_t used;
  FILE  *f = fopen(g_log, "r");

  if (!f) {
    return 0;
  }
  used = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[used] = '\0';

  return strstr(buf, needle) != NULL;
}

/* 找"同一行"同时包含两个子串：比分别 strstr 整份日志更严格，
 * 能抓到"调用了 client-add 但 key 传错"这类回归 */
static int log_line_has(const char *first, const char *second) {
  static char buf[8192];
  char       *line;
  char       *save = NULL;
  size_t      used;
  FILE       *f = fopen(g_log, "r");

  if (!f) {
    return 0;
  }
  used = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[used] = '\0';

  for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
    if (strstr(line, first) && strstr(line, second)) {
      return 1;
    }
  }

  return 0;
}

static void add_node(struct tumgrd_db *db, const char *uid, int client_port, const char *ip_version, int64_t lifetime,
                     const char *xor_key, int64_t last_applied_at) {
  struct tumgrd_node n;

  memset(&n, 0, sizeof(n));
  snprintf(n.uid, sizeof(n.uid), "%s", uid);
  snprintf(n.server_host, sizeof(n.server_host), "%s", KEY);
  n.server_port = PORT;
  n.client_port = client_port;
  snprintf(n.psk, sizeof(n.psk), "psk-value");
  snprintf(n.ip_version, sizeof(n.ip_version), "%s", ip_version);
  snprintf(n.xor_key, sizeof(n.xor_key), "%s", xor_key);
  n.lifetime        = lifetime;
  n.last_applied_at = last_applied_at;
  n.created_at      = 500;
  n.last_updated    = 1000;

  if (tumgrd_db_upsert_node(db, &n, true) != 0) {
    printf("  FAIL: cannot insert %s\n", uid);
    failures++;
  }
}

static int get_node(struct tumgrd_db *db, const char *uid, struct tumgrd_node *out) {
  return tumgrd_db_get_node(db, KEY, PORT, uid, "ipv4", out);
}

static void delete_all_nodes(struct tumgrd_db *db) {
  struct tumgrd_node *list  = NULL;
  size_t              count = 0;
  size_t              i;

  if (tumgrd_db_list_nodes(db, &list, &count) != 0) {
    printf("  FAIL: cannot list nodes\n");
    failures++;
    return;
  }
  for (i = 0; i < count; i++) {
    CHECK(tumgrd_db_delete_node(db, list[i].server_host, list[i].server_port, list[i].uid, list[i].ip_version) == 0);
  }
  tumgrd_db_free_nodes(list);
}

int main(void) {
  struct tumgrd_db     db;
  struct tumgrd_config cfg = {0};
  struct tumgrd_node   out;
  char                 dbpath[512];
  char                 path_env[4096]; /* 开发机的 PATH 可能很长，截断会丢掉 /usr/bin */
  const char          *old_path;
  bool                 db_open = false;

  log_verbosity = -1;

  /* 真的装上 SIGALRM 看门狗：不然超时路径永远走不到，卡住的假工具会把测试挂死 */
  tumgrd_runner_install_watchdog();

  if (!mkdtemp(g_dir)) {
    perror("mkdtemp");
    return 1;
  }
  snprintf(g_log, sizeof(g_log), "%s/calls.log", g_dir);
  snprintf(g_fail, sizeof(g_fail), "%s/FAIL", g_dir);
  snprintf(g_count, sizeof(g_count), "%s/requests", g_dir);
  snprintf(g_ktuctl_fail, sizeof(g_ktuctl_fail), "%s/KTUCTL_FAIL", g_dir);
  snprintf(g_chatty, sizeof(g_chatty), "%s/CHATTY", g_dir);
  snprintf(g_pidfile, sizeof(g_pidfile), "%s/HUNG_PID", g_dir);
  snprintf(dbpath, sizeof(dbpath), "%s/nodes.db", g_dir);

  {
    char tool[512];
    int  rc;

    snprintf(tool, sizeof(tool), "%s/tuctl_client", g_dir);
    rc = write_exec(tool, "#!/bin/sh\n"
                     "echo tuctl_client >> \"$TUMGRD_TEST_LOG\"\n"
                     "cat >> \"$TUMGRD_TEST_LOG\"\n"
                     "if [ -f \"$TUMGRD_TEST_FAIL\" ]; then exit 1; fi\n"
                     "printf 'server updated:\\n'\n"
                     "if [ -f \"$TUMGRD_TEST_CHATTY\" ]; then\n"
                     "  i=0\n"
                     "  while [ $i -lt 120 ]; do\n"
                     "    printf 'stdout-padding-%04d-0123456789012345678901234567890123456789\\n' \"$i\"\n"
                     "    printf 'stderr-padding-%04d-0123456789012345678901234567890123456789\\n' \"$i\" >&2\n"
                     "    i=$((i + 1))\n"
                     "  done\n"
                     "fi\n");
    snprintf(tool, sizeof(tool), "%s/ktuctl", g_dir);
    rc |= write_exec(tool, "#!/bin/sh\n"
                     "echo \"ktuctl $*\" >> \"$TUMGRD_TEST_LOG\"\n"
                     "case \"$*\" in\n"
                     "*client-add*) [ -f \"$TUMGRD_TEST_KTUCTL_FAIL\" ] && exit 1 ;;\n"
                     "esac\n"
                     "exit 0\n");
    if (rc != 0) {
      printf("  FAIL: cannot write the fake tools\n");
      failures++;
      goto out;
    }
  }

  old_path = getenv("PATH");
  snprintf(path_env, sizeof(path_env), "%s:%s", g_dir, old_path ? old_path : "/usr/bin:/bin");
  setenv("PATH", path_env, 1);
  setenv("TUMGRD_TEST_LOG", g_log, 1);
  setenv("TUMGRD_TEST_FAIL", g_fail, 1);
  setenv("TUMGRD_TEST_KTUCTL_FAIL", g_ktuctl_fail, 1);
  setenv("TUMGRD_TEST_CHATTY", g_chatty, 1);
  setenv("TUMGRD_TEST_PIDFILE", g_pidfile, 1);

  /* 先把数据库建好再起假服务：早退时不会留下一个占着端口的子进程，
   * 同一个构建目录的下一次运行也就不会在 bind() 上失败 */
  if (tumgrd_db_open(&db, dbpath) != 0) {
    printf("  FAIL: cannot open test db\n");
    failures++;
    goto out;
  }
  db_open = true; /* 句柄已建立，后面无论成败都要关 */

  if (tumgrd_db_init_schema(&db) != 0) {
    printf("  FAIL: cannot create the schema\n");
    failures++;
    goto out;
  }

  if (restart_server("1.2.3.4\n") != 0) {
    failures++;
    goto out;
  }

  cfg.use_client_ip = false;
  cfg.enable_xor    = true;

  printf("reconcile: first apply\n");
  add_node(&db, "n1", 1443, "ipv4", 0, "key-orig", 0);
  log_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, true) == 0);
  CHECK(get_node(&db, "n1", &out) == 0);
  CHECK(strcmp(out.status, "active") == 0);
  CHECK(strcmp(out.current_ip, "1.2.3.4") == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_NONE);
  CHECK(log_has("server-add"));
  CHECK(log_has("address 1.2.3.4"));
  CHECK(log_line_has("client-add", "key-orig"));

  printf("reconcile: ip unchanged, not forced -> no subprocess\n");
  log_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == 0);
  CHECK(!log_has("tuctl_client"));
  CHECK(!log_has("ktuctl"));

  printf("reconcile: previous error -> retried even when ip is unchanged\n");
  CHECK(tumgrd_db_update_runtime(&db, KEY, PORT, "n1", "ipv4", "1.2.3.4", TUMGRD_STATUS_ERROR, (int64_t) time(NULL)) == 0);
  log_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == 0);
  CHECK(log_has("tuctl_client"));
  CHECK(get_node(&db, "n1", &out) == 0);
  CHECK(strcmp(out.status, "active") == 0);

  printf("reconcile: default-url nodes share one probe per round\n");
  add_node(&db, "n5", 1449, "ipv4", 0, "key-5", 0);
  count_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == 0);
  /* n1 要比对 IP、n5 要首次应用，两者同族同 URL，只该探测一次 */
  CHECK(fake_http_count(g_count) == 1);

  printf("reconcile: a failed probe is shared too\n");
  if (restart_server("192.168.1.1\n") != 0) { /* 非公网地址 -> 探测失败 */
    failures++;
    goto out;
  }
  count_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == -1);
  CHECK(fake_http_count(g_count) == 1);
  if (restart_server("1.2.3.4\n") != 0) {
    failures++;
    goto out;
  }

  printf("reconcile: lifetime expired -> xor key rotated and applied\n");
  add_node(&db, "n2", 1444, "ipv4", 60, "key-old-2", 1);
  log_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == 0);
  CHECK(get_node(&db, "n2", &out) == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_NONE);
  CHECK(strcmp(out.xor_key, "key-old-2") != 0);
  CHECK(out.last_applied_at > 1);
  CHECK(log_has(out.xor_key));

  printf("reconcile: server rejects -> error, rotation kept, retry recovers\n");
  add_node(&db, "n3", 1445, "ipv4", 60, "key-old-3", 1);
  if (write_exec(g_fail, "") != 0) {
    failures++;
    goto out;
  }
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == -1);
  CHECK(get_node(&db, "n3", &out) == 0);
  CHECK(strcmp(out.status, TUMGRD_STATUS_ERROR) == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_PENDING_REMOTE);
  CHECK(strcmp(out.xor_key, out.xor_key_pending) == 0);
  {
    char pending[129];

    snprintf(pending, sizeof(pending), "%s", out.xor_key);
    unlink(g_fail);
    log_reset();
    CHECK(tumgrd_reconcile_all(&db, &cfg, false) == 0);
    CHECK(get_node(&db, "n3", &out) == 0);
    CHECK(out.rotation_state == TUMGRD_ROTATION_NONE);
    CHECK(strcmp(out.status, TUMGRD_STATUS_ACTIVE) == 0);
    /* 恢复时用的必须是那个待生效的 key，不能又换一次 */
    CHECK(strcmp(out.xor_key, pending) == 0);
    CHECK(log_line_has("client-add", pending));
  }

  printf("reconcile: pending local recovery resumes\n");
  add_node(&db, "n4", 1446, "ipv4", 0, "key-old-4", 0);
  CHECK(tumgrd_db_begin_rotation(&db, KEY, PORT, "n4", "ipv4", "key-pending-4", TUMGRD_ROTATION_PENDING_REMOTE, 1) == 0);
  CHECK(tumgrd_db_update_rotation_state(&db, KEY, PORT, "n4", "ipv4", TUMGRD_ROTATION_PENDING_LOCAL_RECOVERY) == 0);
  log_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == 0);
  CHECK(get_node(&db, "n4", &out) == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_NONE);
  CHECK(strcmp(out.xor_key, "key-pending-4") == 0);
  CHECK(strcmp(out.status, TUMGRD_STATUS_ACTIVE) == 0);
  /* 本地客户端必须真的被重建，并且用的是待生效的 key ——
   * 只看数据库状态的话，"直接写 active 不重建本地"也能蒙混过去 */
  CHECK(log_line_has("client-add", "key-pending-4"));

  printf("reconcile: local rebuild fails after the remote accepted -> pending recovery\n");
  /* 远端已应用成功、本地重建失败：必须留下 PENDING_LOCAL_RECOVERY 和待生效的 key，
   * 否则下一轮既不知道要补本地、也不知道该用哪个 key。这里让假 ktuctl 的
   * client-add 失败一次，再从第二轮确认用的是同一个 key。 */
  add_node(&db, "n6", 1450, "ipv4", 60, "key-old-6", 1);
  if (write_exec(g_ktuctl_fail, "") != 0) {
    failures++;
    goto out;
  }
  log_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == -1);
  CHECK(get_node(&db, "n6", &out) == 0);
  CHECK(strcmp(out.status, TUMGRD_STATUS_ERROR) == 0);
  CHECK(out.rotation_state == TUMGRD_ROTATION_PENDING_LOCAL_RECOVERY);
  CHECK(strcmp(out.xor_key, out.xor_key_pending) == 0);
  {
    char pending_key[129];

    snprintf(pending_key, sizeof(pending_key), "%s", out.xor_key);
    CHECK(pending_key[0] != '\0');
    CHECK(strcmp(pending_key, "key-old-6") != 0);

    unlink(g_ktuctl_fail);
    log_reset();
    CHECK(tumgrd_reconcile_all(&db, &cfg, false) == 0);
    CHECK(get_node(&db, "n6", &out) == 0);
    CHECK(strcmp(out.status, TUMGRD_STATUS_ACTIVE) == 0);
    CHECK(out.rotation_state == TUMGRD_ROTATION_NONE);
    /* 同一轮里不能又换一次 key，本地重建也必须用这个 key */
    CHECK(strcmp(out.xor_key, pending_key) == 0);
    CHECK(log_line_has("client-add", pending_key));
  }

  printf("reconcile: output larger than the capture buffers\n");
  /* 子进程往 stdout/stderr 各写 ~7KB。缓冲区满了如果直接关读端，子进程会吃 SIGPIPE
   * 被杀，一次成功的 server-add 就被判成失败。 */
  add_node(&db, "n7", 1451, "ipv4", 0, "key-old-7", 0);
  if (write_exec(g_chatty, "") != 0) {
    failures++;
    goto out;
  }
  log_reset();
  CHECK(tumgrd_reconcile_all(&db, &cfg, false) == 0);
  CHECK(get_node(&db, "n7", &out) == 0);
  CHECK(strcmp(out.status, TUMGRD_STATUS_ACTIVE) == 0);
  CHECK(log_line_has("server-add", "key-old-7"));
  unlink(g_chatty);

  printf("reconcile: the incremental round yields one node per step\n");
  /* 后台 reconcile 用的就是这一套：每步只跑一个节点，中间把控制权还给事件循环 */
  add_node(&db, "s1", 1453, "ipv4", 0, "key-s1", 0);
  add_node(&db, "s2", 1454, "ipv4", 0, "key-s2", 0);
  {
    struct tumgrd_reconcile_round round = {0};

    CHECK(tumgrd_reconcile_round_start(&db, &round, true) == 0);
    CHECK(round.count >= 2);
    /* 第一步只处理第一个节点 */
    CHECK(tumgrd_reconcile_round_step(&db, &cfg, &round) == 1);
    CHECK(round.index == 1);
    while (tumgrd_reconcile_round_step(&db, &cfg, &round) > 0) {
    }
    CHECK(round.index == round.count);
    CHECK(round.failed == 0);
    CHECK(get_node(&db, "s1", &out) == 0);
    CHECK(strcmp(out.status, TUMGRD_STATUS_ACTIVE) == 0);
    CHECK(get_node(&db, "s2", &out) == 0);
    CHECK(strcmp(out.status, TUMGRD_STATUS_ACTIVE) == 0);
    tumgrd_reconcile_round_free(&round);
    CHECK(round.nodes == NULL && round.count == 0);
  }

  printf("reconcile: a node deleted mid-round is skipped\n");
  /* 两次 step 之间事件循环会处理 ubus 请求：删掉一个还没轮到的节点后，那一轮不能
   * 再拿着过期快照去调它的 helper */
  delete_all_nodes(&db);
  add_node(&db, "d1", 1455, "ipv4", 0, "key-d1", 0);
  add_node(&db, "d2", 1456, "ipv4", 0, "key-d2", 0);
  {
    struct tumgrd_reconcile_round round = {0};

    log_reset();
    CHECK(tumgrd_reconcile_round_start(&db, &round, true) == 0);
    CHECK(round.count == 2);
    CHECK(tumgrd_reconcile_round_step(&db, &cfg, &round) == 1);
    CHECK(log_line_has("server-add", "uid d1"));

    CHECK(tumgrd_db_delete_node(&db, KEY, PORT, "d2", "ipv4") == 0);
    log_reset();
    CHECK(tumgrd_reconcile_round_step(&db, &cfg, &round) == 0);
    CHECK(round.failed == 0);
    CHECK(!log_has("uid d2"));
    CHECK(!log_has("tuctl_client"));
    CHECK(!log_has("ktuctl"));
    CHECK(tumgrd_db_get_node(&db, KEY, PORT, "d2", "ipv4", &out) == 1);
    tumgrd_reconcile_round_free(&round);
  }

  printf("reconcile: a node updated mid-round is applied with the new config\n");
  /* 同一轮里被改过的节点要用改后的值去应用，而不是快照里的旧值 */
  delete_all_nodes(&db);
  add_node(&db, "u1", 1457, "ipv4", 0, "key-u1", 0);
  add_node(&db, "u2", 1458, "ipv4", 0, "key-u2", 0);
  {
    struct tumgrd_reconcile_round round = {0};
    struct tumgrd_node           updated;

    CHECK(tumgrd_reconcile_round_start(&db, &round, true) == 0);
    CHECK(round.count == 2);
    CHECK(tumgrd_reconcile_round_step(&db, &cfg, &round) == 1);

    /* u2 还没轮到：改掉它的 description（应用时会作为 comment 传给 ktuctl） */
    CHECK(tumgrd_db_get_node(&db, KEY, PORT, "u2", "ipv4", &updated) == 0);
    snprintf(updated.description, sizeof(updated.description), "fresh-desc");
    CHECK(tumgrd_db_upsert_node(&db, &updated, true) == 0);

    log_reset();
    CHECK(tumgrd_reconcile_round_step(&db, &cfg, &round) == 0);
    CHECK(round.failed == 0);
    CHECK(log_line_has("client-add", "fresh-desc"));
    tumgrd_reconcile_round_free(&round);
  }

  printf("reconcile: an auto node cannot poison the ipv4 slot\n");
  /* 端点只回 v6：自动模式节点会拿到 v6 地址；显式 ipv4 的节点必须自己重新探测并失败，
   * 不能复用那个 v6 地址（两个地址族各占一个缓存槽） */
  if (restart_server("2001:4860:4860::8888\n") != 0) {
    failures++;
    goto out;
  }
  add_node(&db, "a-auto", 1447, "", 0, "key-auto", 0);
  add_node(&db, "a-v4", 1448, "ipv4", 0, "key-v4", 0);
  CHECK(tumgrd_reconcile_all(&db, &cfg, true) == -1);
  CHECK(tumgrd_db_get_node(&db, KEY, PORT, "a-auto", "", &out) == 0);
  CHECK(strcmp(out.current_ip, "2001:4860:4860::8888") == 0);
  CHECK(strcmp(out.status, TUMGRD_STATUS_ACTIVE) == 0);
  CHECK(get_node(&db, "a-v4", &out) == 0);
  CHECK(strcmp(out.status, TUMGRD_STATUS_ERROR) == 0);
  CHECK(strcmp(out.current_ip, "2001:4860:4860::8888") != 0);

  printf("reconcile: the subprocess deadline kills a hung helper\n");
  /* 卡住 30 秒的 tuctl_client：必须在测试构建的 deadline（2s）附近返回失败，子进程
   * 连同它开的子进程都要被杀掉并回收 —— 单线程 daemon 不能在这里被锁住 */
  if (restart_server("1.2.3.4\n") != 0) {
    failures++;
    goto out;
  }
  /* 只留 n9：别的节点在这一轮也会各自调一次（已经卡住的）tuctl_client，
   * 那样量到的时间就不是"一个 deadline"了 */
  delete_all_nodes(&db);
  add_node(&db, "n9", 1452, "ipv4", 0, "key-old-9", 0);
  {
    char tool[512];

    snprintf(tool, sizeof(tool), "%s/tuctl_client", g_dir);
    if (write_exec(tool, "#!/bin/sh\n"
                         "echo $$ > \"$TUMGRD_TEST_PIDFILE\"\n"
                         "sleep 30 &\n"
                         "echo $! >> \"$TUMGRD_TEST_PIDFILE\"\n"
                         "wait\n") != 0) {
      failures++;
      goto out;
    }
  }
  log_reset();
  {
    struct timespec started, finished;
    double          elapsed;
    FILE           *f;

    clock_gettime(CLOCK_MONOTONIC, &started);
    CHECK(tumgrd_reconcile_all(&db, &cfg, false) == -1);
    clock_gettime(CLOCK_MONOTONIC, &finished);
    elapsed = (double) (finished.tv_sec - started.tv_sec) + (double) (finished.tv_nsec - started.tv_nsec) / 1e9;

    /* 不能提前返回（子进程还在跑）也不能等它 30 秒自己退出 */
    CHECK(elapsed >= 1.0);
    CHECK(elapsed < 8.0);
    CHECK(get_node(&db, "n9", &out) == 0);
    CHECK(strcmp(out.status, TUMGRD_STATUS_ERROR) == 0);

    f = fopen(g_pidfile, "r");
    if (f) {
      long child = 0, grandchild = 0;

      if (fscanf(f, "%ld %ld", &child, &grandchild) != 2) {
        child      = 0;
        grandchild = 0;
      }
      fclose(f);
      CHECK(child > 0);
      CHECK(grandchild > 0);
      if (child > 0) {
        /* 直接子进程必须已经被 runner 回收：ECHILD 才算回收过 */
        CHECK(child_reaped((pid_t) child));
      }
      if (grandchild > 0) {
        /* 孙进程只能要求"不再运行"：它被 kill 后是僵尸、由 init 回收 */
        CHECK(wait_process_gone((pid_t) grandchild, 1000));
      }
    } else {
      printf("  FAIL: hung helper never wrote its pid\n");
      failures++;
    }
  }

out:
  if (db_open) {
    tumgrd_db_close(&db);
  }
  fake_http_stop(g_server);
  remove_dir(g_dir);

  printf("%s (%d failure(s))\n", failures ? "FAILED" : "ok", failures);
  return failures ? 1 : 0;
}
