#!/bin/sh
# 交叉编译 ramips 版本；参数透传给 build.sh（如 ./openwrt-ramips.sh select）
exec "$(cd "$(dirname "$0")" && pwd)/build.sh" ramips "$@"
