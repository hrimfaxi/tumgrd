#!/bin/sh
# 真实事件循环下的 reconcile 调度测试 —— 必须在 OpenWrt 设备上以 root 运行，
# 不进 ctest：主机上没有 libubox，编不出带真实 uloop 的测试。
#
#   sh tests/device_schedule_test.sh /path/to/tumgrd
#
# 自己在临时目录里起一个私有 ubusd（独立 socket，不碰系统 ubus 上那个 tumgrd）、
# 一个私有 uhttpd 当 IP 检测服务、一个临时库，PATH 前置假的 tuctl_client/ktuctl。
# 假的 tuctl_client 每次调用都 exit 1，节点停在 error，于是非强制的周期轮次每轮
# 都会重试、真的调 helper。interval 设 10s。看两件事：
#
#   1. 一轮耗时（15s）超过 interval 时，下一轮要等 interval 再开始，不能首尾相接
#      （周期定时器在轮次结束时重排）
#   2. 多节点时节点之间让出事件循环：轮次进行中发的 ubus status 请求，要在本轮
#      剩下的节点之前拿到回复，而不是等整轮跑完
set -u

TUMGRD="${1:-}"
[ -x "$TUMGRD" ] || {
  echo "usage: $0 <path to tumgrd>" >&2
  exit 2
}

for tool in ubus ubusd uhttpd jsonfilter; do
  command -v "$tool" >/dev/null 2>&1 || {
    echo "skip: $tool not found"
    exit 77
  }
done

tmp="$(mktemp -d)" || exit 1
tumgrd_pid=""
ubusd_pid=""
httpd_pid=""
cleanup() {
  for pid in "$tumgrd_pid" "$ubusd_pid" "$httpd_pid"; do
    [ -n "$pid" ] && kill "$pid" 2>/dev/null
  done
  wait 2>/dev/null
  rm -rf "$tmp"
}
trap cleanup EXIT

failures=0
fail() {
  echo "  FAIL: $*"
  failures=$((failures + 1))
}

mkdir -p "$tmp/bin" "$tmp/www"
printf '1.2.3.4\n' >"$tmp/www/ip"

cat >"$tmp/bin/tuctl_client" <<'EOF'
#!/bin/sh
# 记一行"时刻 uid"，卡住 $TUMGRD_SCHED_SLEEP 秒，然后故意失败
uid="?"
while read -r line; do
  case "$line" in
  server-add*) uid="$(printf '%s' "$line" | cut -d' ' -f3)" ;;
  esac
done
printf '%s %s\n' "$(date +%s)" "$uid" >>"$TUMGRD_SCHED_LOG"
sleep "$(cat "$TUMGRD_SCHED_SLEEP")"
exit 1
EOF
cat >"$tmp/bin/ktuctl" <<'EOF'
#!/bin/sh
exit 0
EOF
chmod +x "$tmp/bin/tuctl_client" "$tmp/bin/ktuctl"

export TUMGRD_SCHED_LOG="$tmp/calls.log"
export TUMGRD_SCHED_SLEEP="$tmp/sleep"
echo 0 >"$TUMGRD_SCHED_SLEEP"
: >"$TUMGRD_SCHED_LOG"

port=$((18000 + $$ % 1000))
ubus_sock="$tmp/ubus.sock"

ubusd -s "$ubus_sock" >/dev/null 2>&1 &
ubusd_pid=$!
# -f：uhttpd 默认会自己 fork 到后台，$! 拿到的是那个立刻退出的父进程，cleanup 就杀不到
# 真正的服务进程（会留下以 root 身份跑的私有 uhttpd）
uhttpd -f -p "127.0.0.1:$port" -h "$tmp/www" >"$tmp/httpd.log" 2>&1 &
httpd_pid=$!

# busybox 的 sleep 不支持小数，轮询一律按秒
i=0
while [ ! -S "$ubus_sock" ] && [ "$i" -lt 10 ]; do
  sleep 1
  i=$((i + 1))
done

PATH="$tmp/bin:$PATH" "$TUMGRD" -d "$tmp/db" -s "$ubus_sock" -i 10 --no-client-ip \
  --log-level info >"$tmp/tumgrd.log" 2>&1 &
tumgrd_pid=$!

i=0
while ! ubus -s "$ubus_sock" list tumgrd 2>/dev/null | grep -q '^tumgrd$' && [ "$i" -lt 20 ]; do
  sleep 1
  i=$((i + 1))
done
ubus -s "$ubus_sock" list tumgrd 2>/dev/null | grep -q '^tumgrd$' || {
  echo "  FAIL: tumgrd never registered on the private ubusd"
  sed -n '1,20p' "$tmp/tumgrd.log"
  exit 1
}

# 端口被占之类的问题会让私有 uhttpd 启动即退出，后面就会去问别的 HTTP 服务
kill -0 "$httpd_pid" 2>/dev/null || {
  echo "  FAIL: private uhttpd failed to start on port $port"
  cat "$tmp/httpd.log"
  exit 1
}

register_node() { # register_node <uid> <client_port>
  ubus -s "$ubus_sock" call tumgrd register "{\"uid\":\"$1\",\"server_host\":\"10.0.0.1\",\"server_port\":14801,\"client_port\":$2,\"psk\":\"x\",\"ip_version\":\"ipv4\",\"ip_check_url\":\"http://127.0.0.1:$port/ip\"}" \
    >/dev/null 2>&1
}

node_count() {
  ubus -s "$ubus_sock" call tumgrd status '{}' 2>/dev/null | jsonfilter -e '@.count' 2>/dev/null | tr -d '\n'
}

calls() {
  wc -l <"$TUMGRD_SCHED_LOG" | tr -d ' '
}

wait_calls() { # wait_calls <n> <timeout_s>
  n=$1
  deadline=$(($(date +%s) + $2))
  while [ "$(calls)" -lt "$n" ]; do
    [ "$(date +%s)" -ge "$deadline" ] && return 1
    sleep 1
  done
  return 0
}

# ---------------------------------------------------------- 场景 2：让出事件循环
echo "schedule: nodes yield to ubus requests between them"
echo 4 >"$TUMGRD_SCHED_SLEEP"
register_node n1 1443 || fail "注册 n1 失败"
register_node n2 1444 || fail "注册 n2 失败"
register_node n3 1445 || fail "注册 n3 失败"
# 三个节点必须真的都在库里，否则这个场景退化成单节点、根本量不出让出事件循环
[ "$(node_count)" = "3" ] || fail "场景准备阶段库里有 $(node_count) 个节点，期望 3 个"

# 等一个后台轮次开始（三条日志里出现第一条）
: >"$TUMGRD_SCHED_LOG"
if wait_calls 1 40; then
  started=$(date +%s)
  if ubus -s "$ubus_sock" call tumgrd status '{}' >/dev/null 2>&1; then
    elapsed=$(($(date +%s) - started))
    # 三个节点各 4 秒：等到第一个节点结束就能回复（约 4 秒），
    # 同步跑完一整轮则要 12 秒左右
    [ "$elapsed" -le 7 ] || fail "status 等了 ${elapsed}s 才回来（一轮约 12s，说明节点之间没让出事件循环）"
  else
    fail "轮次进行中 ubus status 调用失败"
  fi
else
  fail "后台轮次没有开始（40s 内没看到 helper 调用）"
fi

# ------------------------------------------------- 场景 1：轮次超过 interval 后的间隔
echo "schedule: a round longer than the interval keeps the interval before the next"
ubus -s "$ubus_sock" call tumgrd deregister '{"uid":"n2","server_host":"10.0.0.1","server_port":14801,"ip_version":"ipv4"}' >/dev/null 2>&1 ||
  fail "注销 n2 失败"
ubus -s "$ubus_sock" call tumgrd deregister '{"uid":"n3","server_host":"10.0.0.1","server_port":14801,"ip_version":"ipv4"}' >/dev/null 2>&1 ||
  fail "注销 n3 失败"
[ "$(node_count)" = "1" ] || fail "场景准备阶段库里有 $(node_count) 个节点，期望只剩 1 个"

# 先让剩下的收尾在 sleep=0 下跑干净，再切到 15s
echo 0 >"$TUMGRD_SCHED_SLEEP"
sleep 3
: >"$TUMGRD_SCHED_LOG"
echo 15 >"$TUMGRD_SCHED_SLEEP"

if wait_calls 1 40; then
  first=$(head -n 1 "$TUMGRD_SCHED_LOG" | cut -d' ' -f1)
  if wait_calls 2 80; then
    second=$(sed -n 2p "$TUMGRD_SCHED_LOG" | cut -d' ' -f1)
    gap=$((second - first))
    # 一轮 15s，interval 10s：重排后下一轮应在 25s 左右开始；不重排则是 15s。
    # 给真机调度/计时误差留余量，但也要有上限，否则定时器被设成几十秒也能过
    [ "$gap" -ge 20 ] && [ "$gap" -le 35 ] ||
      fail "两轮之间隔了 ${gap}s（一轮 15s、interval 10s，重排后应约 25s，允许 20-35s）"
  else
    fail "80s 内没等到第二轮（周期定时器没有重新触发？）"
  fi
else
  fail "15s 轮次没有开始"
fi

if [ "$failures" -eq 0 ]; then
  echo "ok (0 failure(s))"
  exit 0
fi

echo "FAILED ($failures failure(s))"
echo "--- calls:"
cat "$TUMGRD_SCHED_LOG"
echo "--- tumgrd log tail:"
tail -n 20 "$tmp/tumgrd.log"
exit 1
