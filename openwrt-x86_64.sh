#!/bin/sh
# 交叉编译 x86_64 版本；参数透传给 build.sh（如 ./openwrt-x86_64.sh select）
exec "$(cd "$(dirname "$0")" && pwd)/build.sh" x86_64 "$@"
