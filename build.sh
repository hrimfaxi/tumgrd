#!/bin/sh
# 交叉编译 tumgrd。
#
#   ./openwrt-aarch64.sh      编译 aarch64（mediatek-filogic）版本
#   ./openwrt-x86_64.sh       编译 x86_64 版本
#   ./openwrt-ramips.sh       编译 ramips（mipsel）版本
#   ./build.sh <arch>         同上，手动指定架构
#
# 每个架构选定的 SDK 缓存在 .sdk-<arch>.conf。同一架构下只有一个 SDK 时自动
# 使用；有多个时首次运行用 gum 选择。追加 select 可重新选择：
#   ./openwrt-aarch64.sh select
#
# 环境变量：OPENWRT_SDK 直接指定 SDK 路径，SDK_ROOT 改变候选目录（默认 ~/temp）。
set -e

SRC_DIR="$(cd "$(dirname "$0")" && pwd)"
SDK_ROOT="${SDK_ROOT:-$HOME/temp}"

die() {
  echo "build: $*" >&2
  exit 1
}

# 从 SDK 里实际的工具链目录名推导架构。必须与 openwrt.cmake 支持的目标一致：
# 只认 aarch64_cortex-a53 / x86_64 / mipsel_24kc，别的目标（比如 cortex-a72）即使
# 架构相同也不认，否则会选中一个 CMake 配不出来的 SDK 并写进缓存。
arch_of_sdk() {
  local tc
  tc="$(ls -d "$1"/staging_dir/toolchain-*_gcc-* 2>/dev/null | head -n 1)"
  case "${tc##*/}" in
  toolchain-aarch64_cortex-a53_*) echo aarch64 ;;
  toolchain-x86_64_*) echo x86_64 ;;
  toolchain-mipsel_24kc_*) echo ramips ;;
  esac
}

find_sdk() {
  for d in "$SDK_ROOT"/openwrt-sdk-*/; do
    [ -d "$d/staging_dir" ] || continue
    if [ "$(arch_of_sdk "$d")" = "$ARCH" ]; then
      printf '%s\n' "${d%/}"
    fi
  done
  return 0
}

ARCH="${1:-}"
[ -n "$ARCH" ] || die "用法: $0 <aarch64|x86_64|ramips> [select]"
shift

SDK_CONF="$SRC_DIR/.sdk-$ARCH.conf"

if [ -n "${OPENWRT_SDK:-}" ]; then
  SDK="$OPENWRT_SDK"
elif [ "${1:-}" = "select" ] || [ ! -s "$SDK_CONF" ]; then
  candidates="$(find_sdk)"
  [ -n "$candidates" ] ||
    die "$SDK_ROOT 下没有可用的 $ARCH SDK（支持的 toolchain 目标：aarch64_cortex-a53 / x86_64 / mipsel_24kc）"

  if [ "$(printf '%s\n' "$candidates" | wc -l)" -eq 1 ]; then
    SDK="$candidates"
  else
    command -v gum >/dev/null 2>&1 || die "有多个 $ARCH SDK，需要 gum 选择；也可把路径写进 $SDK_CONF"
    SDK="$(printf '%s\n' "$candidates" | gum choose --header "选择 $ARCH 的 OpenWrt SDK")" || true
    [ -n "$SDK" ] || die "没有选择 SDK"
  fi

  printf '%s\n' "$SDK" >"$SDK_CONF"
  echo "build: 已保存到 $SDK_CONF"
else
  SDK="$(cat "$SDK_CONF")"
fi

[ -d "$SDK/staging_dir" ] || die "SDK 不存在: $SDK（用 ./openwrt-$ARCH.sh select 重新选择）"
[ "$(arch_of_sdk "$SDK")" = "$ARCH" ] ||
  die "$SDK 里没有 $ARCH 可用的工具链（支持的 toolchain 目标：aarch64_cortex-a53 / x86_64 / mipsel_24kc）"

export STAGING_DIR="$SDK/staging_dir"

echo "build: SDK  = $SDK"
echo "build: ARCH = $ARCH"

rm -rf "$SRC_DIR/build"
cmake -S "$SRC_DIR" -B "$SRC_DIR/build" \
  -DCMAKE_TOOLCHAIN_FILE="$SRC_DIR/openwrt.cmake" \
  -DOPENWRT_SDK_PATH="$SDK" \
  -DARCH="$ARCH" \
  -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build "$SRC_DIR/build" --target all -- -j"$(nproc 2>/dev/null || echo 4)"

echo "build: 完成 -> $SRC_DIR/build/tumgrd"
