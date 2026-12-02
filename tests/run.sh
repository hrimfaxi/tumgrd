#!/bin/sh
# 主机侧测试的便捷入口：配置、构建、跑 ctest。
#
#   ./tests/run.sh                       全部
#   ./tests/run.sh -R reconcile          只跑匹配的（参数透传给 ctest）
#   CC=clang ./tests/run.sh              换编译器
#   TUMGRD_TEST_BUILD=/tmp/t ./tests/run.sh   换构建目录
#
# 等价于手动三步：
#   cmake -S tests -B build-tests && cmake --build build-tests && (cd build-tests && ctest)
#
# 构建目录默认是仓库内的 build-tests/（已 gitignore）。换编译器要换目录或先删掉它，
# 否则 CMake 会沿用缓存里的编译器。
set -e

here="$(cd "$(dirname "$0")" && pwd)"
build="${TUMGRD_TEST_BUILD:-$here/../build-tests}"

if [ -n "${CC:-}" ]; then
  cmake -S "$here" -B "$build" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER="$CC"
else
  cmake -S "$here" -B "$build" -DCMAKE_BUILD_TYPE=Debug
fi
cmake --build "$build"
cd "$build"
ctest --output-on-failure "$@"
