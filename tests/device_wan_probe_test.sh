#!/bin/sh
# WAN ifup 时共享探测缓存失效 —— 真机测试，不进 ctest。
#
# 需要一份把「默认 IP 检测 URL」指到本地测试端口的 tumgrd：
#
#     TUMGRD_DEFAULT_IP_CHECK_URL="http://127.0.0.1:18099/"
#
# 端口写死是因为它是编译期常量（临时改 src/tumgrd.h 再交叉编译最省事）。主机测试
# 做不了这件事：主机侧没有 libubox，起不了真实事件循环和 ubus 事件。
#
#   sh tests/device_wan_probe_test.sh <tumgrd 二进制路径>
#
# 场景：三个都用默认 URL 的节点共享一轮里的一次探测。第一个节点的 helper 正卡着时，
# 把本地检测服务的应答从 1.2.3.4 换成 5.6.7.8，并向私有 ubus 发一个
# network.interface ifup 事件；这一轮里还没轮到的节点必须重新探测、拿到 5.6.7.8，
# 不能继续用轮次开始时缓存下来的 1.2.3.4。
set -u

TUMGRD="${1:-}"
[ -x "$TUMGRD" ] || {
  echo "usage: $0 <tumgrd built with TUMGRD_DEFAULT_IP_CHECK_URL=http://127.0.0.1:18099/>" >&2
  exit 2
}

for tool in ubus ubusd uhttpd; do
  command -v "$tool" >/dev/null 2>&1 || {
    echo "skip: $tool not found"
    exit 77
  }
done

port=18099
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

# 默认 URL 的 path 是 "/"，uhttpd 目录索引会取 index.html 当作响应体
mkdir -p "$tmp/bin" "$tmp/www"
printf '1.2.3.4\n' >"$tmp/www/index.html"

cat >"$tmp/bin/tuctl_client" <<'EOF'
#!/bin/sh
# 记 "时刻 uid 地址"，卡 $TUMGRD_SCHED_SLEEP 秒，然后成功
uid="?"
addr="?"
while read -r line; do
  case "$line" in
  server-add*)
    uid="$(printf '%s' "$line" | cut -d' ' -f3)"
    addr="$(printf '%s' "$line" | cut -d' ' -f7)"
    ;;
  esac
done
printf '%s %s %s\n' "$(date +%s)" "$uid" "$addr" >>"$TUMGRD_SCHED_LOG"
sleep "$(cat "$TUMGRD_SCHED_SLEEP")"
printf 'server updated:\n'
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

ubus_sock="$tmp/ubus.sock"
ubusd -s "$ubus_sock" >/dev/null 2>&1 &
ubusd_pid=$!
uhttpd -f -p "127.0.0.1:$port" -h "$tmp/www" >"$tmp/httpd.log" 2>&1 &
httpd_pid=$!

i=0
while [ ! -S "$ubus_sock" ] && [ "$i" -lt 10 ]; do
  sleep 1
  i=$((i + 1))
done

PATH="$tmp/bin:$PATH" "$TUMGRD" -d "$tmp/db" -s "$ubus_sock" -i 3600 --no-client-ip \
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

# 不传 ip_check_url：三个节点都用默认 URL，才会共用同一份探测缓存
register_node() { # register_node <uid> <client_port>
  ubus -s "$ubus_sock" call tumgrd register "{\"uid\":\"$1\",\"server_host\":\"10.0.0.1\",\"server_port\":14801,\"client_port\":$2,\"psk\":\"x\",\"ip_version\":\"ipv4\"}" \
    >/dev/null 2>&1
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

wan_ifup() {
  ubus -s "$ubus_sock" send network.interface '{"action":"ifup","interface":"wan"}' >/dev/null 2>&1
}

echo "wan probe: the shared probe result is dropped when the WAN comes up"
register_node p1 1443 || fail "注册 p1 失败"
register_node p2 1444 || fail "注册 p2 失败"
register_node p3 1445 || fail "注册 p3 失败"

# helper 卡 4 秒：足够在第一个节点执行期间改应答并发事件
echo 4 >"$TUMGRD_SCHED_SLEEP"
: >"$TUMGRD_SCHED_LOG"
wan_ifup || fail "第一次 WAN ifup 发送失败"

if wait_calls 1 30; then
  # 变化之前那条日志也得对上：首个节点是 p1、地址是旧的 1.2.3.4。不然检测服务要是
  # 从一开始就在答新地址（端口被别的服务占了之类），这个测试会假通过
  first=$(sed -n 1p "$TUMGRD_SCHED_LOG" | cut -d' ' -f2-3)
  [ "$first" = "p1 1.2.3.4" ] || fail "首个节点的调用应为 p1 1.2.3.4，实际为 $first"

  # p1 正在跑：检测服务改答新地址，再发一个 ifup 事件（生产代码在这里清空缓存）
  printf '5.6.7.8\n' >"$tmp/www/index.html"
  wan_ifup || fail "第二次 WAN ifup 发送失败"

  if wait_calls 2 30; then
    second=$(sed -n 2p "$TUMGRD_SCHED_LOG")
    second_uid=$(printf '%s' "$second" | cut -d' ' -f2)
    second_addr=$(printf '%s' "$second" | cut -d' ' -f3)
    [ "$second_uid" = "p2" ] || fail "第二个被应用的节点是 $second_uid，期望 p2"
    [ "$second_addr" = "5.6.7.8" ] ||
      fail "$second_uid 用的是 $second_addr（换了地址并发了 WAN ifup 之后，当前轮次该重新探测，期望 5.6.7.8）"
  else
    fail "30s 内没等到第二个节点的调用"
  fi
else
  fail "30s 内没等到第一轮开始"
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
