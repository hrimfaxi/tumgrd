#!/bin/sh
# 交叉编译 aarch64 版本；参数透传给 build.sh（如 ./openwrt-aarch64.sh select）
exec "$(cd "$(dirname "$0")" && pwd)/build.sh" aarch64 "$@"
