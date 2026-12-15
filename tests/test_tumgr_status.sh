#!/bin/sh
# tumgr status 的回归测试：用假 ubus + 假 jsonfilter 喂固定的 status 回复。
#
# 覆盖：正常表格、值里含换行导致列错位时的回退、旧版 tumgrd 缺字段时的回退、
# -json 原样透传、ubus 调用失败与 jsonfilter 缺失时不再假装"没有节点"。每个表格场景都按 UID 精确核对端点列（host / server_port /
# client_port），这样"行列串位"一定会被抓到。
#
#   sh tests/test_tumgr_status.sh <path to tumgr>
set -u

here="$(cd "$(dirname "$0")" && pwd)"
tumgr="${1:-}"
[ -x "$tumgr" ] || {
  echo "usage: $0 <path to tumgr>" >&2
  exit 2
}

command -v python3 >/dev/null 2>&1 || {
  echo "skip: python3 not found"
  exit 77
}

tmp="$(mktemp -d)" || exit 1
trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp/bin"
cp "$here/fake_tumgrd.py" "$tmp/bin/_fake_tumgrd"
chmod +x "$tmp/bin/_fake_tumgrd"
ln -s _fake_tumgrd "$tmp/bin/ubus"
ln -s _fake_tumgrd "$tmp/bin/jsonfilter"

export PATH="$tmp/bin:$PATH"
export UBUS_BIN=ubus
export TUMGRD_FAKE_LOG="$tmp/calls.log"
export TUMGRD_FAKE_STATUS="$tmp/status.json"
export NO_COLOR=1

failures=0
out=""
calls=0

fail() {
  echo "  FAIL: $*"
  failures=$((failures + 1))
}

run_status() {
  : >"$TUMGRD_FAKE_LOG"
  out="$("$tumgr" status 2>&1)" || fail "tumgr status 退出码非 0"
  calls=$(grep -c '^jsonfilter$' "$TUMGRD_FAKE_LOG" 2>/dev/null)
  [ -n "$calls" ] || calls=0
}

rows() {
  printf '%s\n' "$out" | awk '$1 ~ /^n[0-9]+$/' | wc -l
}

row_has() { # row_has <uid> <pattern>
  printf '%s\n' "$out" | awk -v u="$1" '$1 == u' | grep -q -- "$2" || fail "uid $1 行内缺少 '$2'"
}

row_col() { # row_col <uid> <column>：列序按表头，UPDATED 之前可用
  printf '%s\n' "$out" | awk -v u="$1" -v c="$2" '$1 == u { print $c }'
}

expect_endpoint() { # expect_endpoint <uid> <host> <server_port> <client_port>
  actual="$(row_col "$1" 2)"
  [ "$actual" = "$2" ] || fail "uid $1 的 host 应为 '$2'，实际 '$actual'"
  actual="$(row_col "$1" 3)"
  [ "$actual" = "$3" ] || fail "uid $1 的 server_port 应为 '$3'，实际 '$actual'"
  actual="$(row_col "$1" 4)"
  [ "$actual" = "$4" ] || fail "uid $1 的 client_port 应为 '$4'，实际 '$actual'"
}

node() { # node <uid> <host json> <sport> <cport> <extra json>
  printf '%s' "{\"uid\":\"$1\",\"server_host\":$2,\"server_port\":$3,\"psk\":\"x\",\"client_port\":$4,"
  printf '%s' "\"current_ip\":\"1.2.3.4\",\"node_status\":\"active\",\"created_at\":1,\"last_updated\":1796000000,"
  printf '%s' "$5}"
}

# ------------------------------------------------ 假 jsonfilter 的退出码
# 真机行为：单个表达式部分命中 → 0；任一表达式完全无匹配 → 1
echo "fake jsonfilter: exit codes"
if ! printf '{"nodes":[{"uid":"x"}]}' | jsonfilter -e '@.nodes[*].uid' >/dev/null 2>&1; then
  fail "通配表达式命中时应返回 0"
fi
if ! printf '{"nodes":[{"uid":"x"},{"other":1}]}' | jsonfilter -e '@.nodes[*].uid' >/dev/null 2>&1; then
  fail "通配表达式部分命中时应返回 0"
fi
if printf '{"nodes":[{"uid":"x"}]}' | jsonfilter -e '@.nodes[*].uid' -e '@.nodes[*].nope' >/dev/null 2>&1; then
  fail "有表达式完全无匹配时应返回 1"
fi
if printf '{"nodes":[{"uid":"x"}]}' | jsonfilter -e '@.nodes[3].uid' >/dev/null 2>&1; then
  fail "索引越界时应返回 1"
fi

# ---------------------------------------------------------------- 正常情况
{
  printf '{"status":"ok","count":3,"nodes":['
  node n1 '"a.example"' 14801 1441 '"memlimit":0,"ip_version":"ipv4","xor":"","lifetime":0,"rotation_state":0'
  printf ','
  node n2 '"b.example"' 14802 1442 '"memlimit":0,"ip_version":"ipv4","xor":"ab","lifetime":0,"rotation_state":1'
  printf ','
  node n3 '"c.example"' 14803 1443 '"memlimit":0,"ip_version":"ipv4","xor":"","lifetime":0,"rotation_state":0'
  printf ']}\n'
} >"$TUMGRD_FAKE_STATUS"

echo "tumgr status: normal"
run_status
[ "$(rows)" -eq 3 ] || fail "应有 3 行，实际 $(rows)"
[ "$calls" -eq 14 ] || fail "快路径应只调 14 次 jsonfilter，实际 $calls"
expect_endpoint n1 a.example 14801 1441
expect_endpoint n2 b.example 14802 1442
expect_endpoint n3 c.example 14803 1443
row_has n2 pending-remote

# ------------------------------------------------- 值里含换行 -> 列错位回退
{
  printf '{"status":"ok","count":3,"nodes":['
  node n1 '"a2.example"' 14811 1451 '"memlimit":0,"ip_version":"ipv4","xor":"","lifetime":0,"rotation_state":0'
  printf ','
  node n2 '"evil\nhost.example"' 14812 1452 '"memlimit":0,"ip_version":"ipv4","xor":"","lifetime":0,"rotation_state":0'
  printf ','
  node n3 '"c2.example"' 14813 1453 '"memlimit":0,"ip_version":"ipv4","xor":"","lifetime":0,"rotation_state":0'
  printf ']}\n'
} >"$TUMGRD_FAKE_STATUS"

echo "tumgr status: a newline inside server_host"
run_status
[ "$(rows)" -eq 3 ] || fail "回退后仍应有 3 行，实际 $(rows)"
expect_endpoint n1 a2.example 14811 1451
expect_endpoint n2 evilhost.example 14812 1452 # 换行被去掉，而不是多出一行
expect_endpoint n3 c2.example 14813 1453      # 后面的行没有被串进来
[ "$calls" -gt 14 ] || fail "值里有换行时应走逐节点回退，实际 $calls 次"

# ------------------------------------------------ 旧版 tumgrd 缺可选字段
{
  printf '{"status":"ok","count":3,"nodes":['
  node n1 '"a3.example"' 14821 1461 '"memlimit":0,"ip_version":"ipv4","xor":"","lifetime":0,"rotation_state":0'
  printf ','
  node n2 '"b3.example"' 14822 1462 '"lifetime":0'
  printf ','
  node n3 '"c3.example"' 14823 1463 '"memlimit":0,"ip_version":"ipv4","xor":"","lifetime":0,"rotation_state":0'
  printf ']}\n'
} >"$TUMGRD_FAKE_STATUS"

echo "tumgr status: an older tumgrd omits fields"
run_status
[ "$(rows)" -eq 3 ] || fail "缺字段时仍应有 3 行，实际 $(rows)"
expect_endpoint n1 a3.example 14821 1461
expect_endpoint n2 b3.example 14822 1462
expect_endpoint n3 c3.example 14823 1463
[ "$(row_col n2 5)" = "0" ] || fail "缺 memlimit 应显示 0，实际 '$(row_col n2 5)'"
[ "$(row_col n2 6)" = "-" ] || fail "缺 ip_version 应显示 -，实际 '$(row_col n2 6)'"
[ "$calls" -gt 14 ] || fail "缺字段时应走逐节点回退，实际 $calls 次"

# ----------------------------------------------------------- 空节点列表（正常）
{
  printf '{"status":"ok","count":0,"nodes":[]}\n'
} >"$TUMGRD_FAKE_STATUS"

echo "tumgr status: no nodes"
run_status
[ "$(rows)" -eq 0 ] || fail "空库时不应有数据行，实际 $(rows)"
printf '%s\n' "$out" | grep -q "UID" || fail "空库时仍应打印表头"

# --------------------------------------------- 回复里 status 不是 ok（业务失败）
{
  printf '{"status":"error","message":"database unavailable"}\n'
} >"$TUMGRD_FAKE_STATUS"

echo "tumgr status: daemon reports an error status"
out="$("$tumgr" status 2>&1)"
rc=$?
[ "$rc" -eq 2 ] || fail "status=error 时应以 2 退出，实际 $rc"
printf '%s\n' "$out" | grep -q "status" || fail "status=error 时应报错，实际输出: $out"
printf '%s\n' "$out" | grep -q "UID" && fail "status=error 时不应打印表头"

# ---------------------------------------- 回复结构不完整（ok 但没有合法的 nodes）
for bad in '{"status":"ok","count":3}' '{"status":"ok","count":0,"nodes":null}' \
  '{"status":"ok","count":0,"nodes":{}}' '{"status":"ok","count":0,"nodes":"x"}' \
  '{"status":"ok","count":0,"nodes":"[]"}' '{"status":"ok","count":0,"nodes":"[broken"}'; do
  echo "tumgr status: malformed reply $bad"
  printf '%s\n' "$bad" >"$TUMGRD_FAKE_STATUS"

  out="$("$tumgr" status 2>&1)"
  rc=$?
  [ "$rc" -eq 2 ] || fail "nodes 不合法时应以 2 退出，实际 $rc"
  printf '%s\n' "$out" | grep -q "nodes" || fail "nodes 不合法时应报错，实际输出: $out"
  printf '%s\n' "$out" | grep -q "UID" && fail "nodes 不合法时不应打印表头"
done

# ------------------------------------------------------------ -json 直通
# 用文件 + cmp 比较：既不看命令替换（会吞末尾换行），也能发现丢节点或混入诊断文本
echo "tumgr status: -json passthrough"
ubus call tumgrd status '{}' >"$tmp/ubus.json" 2>"$tmp/ubus.err"
"$tumgr" status -json >"$tmp/tumgr.json" 2>"$tmp/tumgr.err" || fail "-json 退出码非 0"
cmp -s "$tmp/ubus.json" "$tmp/tumgr.json" || fail "-json 输出与 ubus 回复不是逐字节一致"
[ -s "$tmp/tumgr.err" ] && fail "-json 不应向 stderr 写东西"
[ -s "$tmp/ubus.json" ] || fail "假 ubus 没有输出，比较无意义"

# ------------------------------------------- ubus 调用失败（daemon 没在跑）
echo "tumgr status: ubus call fails"
mkdir -p "$tmp/fail-bin"
ln -s "$tmp/bin/_fake_tumgrd" "$tmp/fail-bin/jsonfilter"
cat >"$tmp/fail-bin/ubus" <<'EOF'
#!/bin/sh
echo "Command failed: Not found" >&2
exit 1
EOF
chmod +x "$tmp/fail-bin/ubus"

out="$(PATH="$tmp/fail-bin:$PATH" "$tumgr" status 2>&1)"
rc=$?
[ "$rc" -eq 2 ] || fail "ubus 失败时应以 2 退出，实际 $rc"
printf '%s\n' "$out" | grep -q "ubus call failed" || fail "ubus 失败时应报错，实际输出: $out"
printf '%s\n' "$out" | grep -q "UID" && fail "ubus 失败时不应打印表头"

# ------------------------------------------------------------ jsonfilter 缺失
echo "tumgr status: jsonfilter missing"
mkdir -p "$tmp/nojf-bin"
ln -s "$tmp/bin/_fake_tumgrd" "$tmp/nojf-bin/ubus"
# 不能靠"宿主机上恰好没有 jsonfilter"：直接放一个调用即 127 的同名命令，
# 这样无论开发机装没装 jsonfilter，测的都是"命令不可用"这条路径
cat >"$tmp/nojf-bin/jsonfilter" <<'EOF'
#!/bin/sh
exit 127
EOF
chmod +x "$tmp/nojf-bin/jsonfilter"

out="$(PATH="$tmp/nojf-bin:$PATH" "$tumgr" status 2>&1)"
rc=$?
[ "$rc" -eq 2 ] || fail "jsonfilter 缺失时应以 2 退出，实际 $rc"
printf '%s\n' "$out" | grep -q "jsonfilter" || fail "jsonfilter 缺失时应报错，实际输出: $out"
printf '%s\n' "$out" | grep -q "UID" && fail "jsonfilter 缺失时不应打印表头"

if [ "$failures" -eq 0 ]; then
  echo "ok (0 failure(s))"
  exit 0
fi

echo "FAILED ($failures failure(s))"
exit 1
