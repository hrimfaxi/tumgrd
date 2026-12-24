#!/bin/sh
# tumgr 命令行到 ubus 载荷的回归测试：deregister / refresh 必须可以省略 -ip-version
# （载荷里是空串，对应注册时的"自动"），否则没指定 ip_version 注册的节点根本注销
# 不了、也刷新不了。
#
#   sh tests/test_tumgr_cli.sh <path to tumgr>
set -u

tumgr="${1:-}"
[ -x "$tumgr" ] || {
  echo "usage: $0 <path to tumgr>" >&2
  exit 2
}

tmp="$(mktemp -d)" || exit 1
trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp/bin"
cat >"$tmp/bin/ubus" <<'EOF'
#!/bin/sh
: >"$TUMGRD_FAKE_ARGS"
for a in "$@"; do
  printf '%s\n' "$a" >>"$TUMGRD_FAKE_ARGS"
done
printf '{}\n'
EOF
chmod +x "$tmp/bin/ubus"

export PATH="$tmp/bin:$PATH"
export UBUS_BIN=ubus
export TUMGRD_FAKE_ARGS="$tmp/args"

failures=0

fail() {
  echo "  FAIL: $*"
  failures=$((failures + 1))
}

run_tumgr() {
  : >"$TUMGRD_FAKE_ARGS"
  "$tumgr" "$@" >"$tmp/out" 2>"$tmp/err" || {
    fail "tumgr $* 退出码非 0: $(cat "$tmp/err")"
    return 1
  }
  return 0
}

payload_has() {
  grep -qF -- "$1" "$TUMGRD_FAKE_ARGS"
}

echo "tumgr cli: ip-version may be omitted"

run_tumgr deregister -uid u1 -server-host h1 -server-port 14801 &&
  { payload_has '"ip_version":""' || fail "deregister 省略 -ip-version 时载荷里应是空串，实际: $(cat "$TUMGRD_FAKE_ARGS")"; }

run_tumgr refresh -uid u1 -server-host h1 -server-port 14801 &&
  { payload_has '"ip_version":""' || fail "refresh 省略 -ip-version 时载荷里应是空串，实际: $(cat "$TUMGRD_FAKE_ARGS")"; }

run_tumgr deregister -uid u1 -server-host h1 -server-port 14801 -ip-version ipv4 &&
  { payload_has '"ip_version":"ipv4"' || fail "deregister -ip-version ipv4 应原样进载荷"; }

run_tumgr refresh -uid u1 -server-host h1 -server-port 14801 -ip-version ipv6 &&
  { payload_has '"ip_version":"ipv6"' || fail "refresh -ip-version ipv6 应原样进载荷"; }

run_tumgr register -uid u1 -server-host h1 -server-port 14801 -client-port 1443 -psk p &&
  { payload_has '"ip_version"' && fail "register 没给 -ip-version 时不应发送 ip_version 字段"; }

echo "tumgr cli: control characters in values are escaped, not left raw"

run_tumgr register -uid u1 -server-host h1 -server-port 14801 -client-port 1443 -psk "$(printf 'a\tb\rc')" &&
  { payload_has '"psk":"a\tb\rc"' || fail "psk 里的 tab/CR 应转义成 JSON 的 \\t/\\r，实际: $(cat "$TUMGRD_FAKE_ARGS")"; }
if grep -q "$(printf '\t')" "$TUMGRD_FAKE_ARGS"; then
  fail "载荷里不应出现裸 tab"
fi

echo "tumgr cli: leading-zero integer arguments are rejected"

if "$tumgr" register -uid u1 -server-host h1 -server-port 007 -client-port 1443 -psk p >/dev/null 2>&1; then
  fail "server-port 007 应被拒绝"
fi
"$tumgr" register -uid u1 -server-host h1 -server-port 0 -client-port 1443 -psk p >/dev/null 2>&1 ||
  fail "server-port 0 应通过语法校验（交给守护进程做范围校验）"

if [ "$failures" -eq 0 ]; then
  echo "ok (0 failure(s))"
  exit 0
fi

echo "FAILED ($failures failure(s))"
exit 1
