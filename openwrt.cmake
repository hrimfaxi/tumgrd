# OpenWrt 交叉编译工具链配置
#
# 推荐用 ./build.sh 编译：它会缓存 SDK 路径并自动推导 ARCH。
# 手动使用：
#   cmake -DCMAKE_TOOLCHAIN_FILE=$(pwd)/openwrt.cmake \
#         -DOPENWRT_SDK_PATH=$HOME/temp/openwrt-sdk-25.12.6-mediatek-filogic_gcc-14.3.0_musl.Linux-x86_64 \
#         -DARCH=aarch64 -B build .

set(CMAKE_SYSTEM_NAME Linux)

# try_compile 会在子工程里重新 include 本文件，且不带命令行变量：
# 这些变量必须显式传递，否则子工程里 OPENWRT_SDK_PATH 为空。
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES OPENWRT_SDK_PATH ARCH)

if(NOT EXISTS "${OPENWRT_SDK_PATH}/staging_dir")
  message(FATAL_ERROR "OPENWRT_SDK_PATH 无效: '${OPENWRT_SDK_PATH}'\n用 ./build.sh select 重新选择 SDK")
endif()

if(ARCH STREQUAL "aarch64")
  set(CMAKE_SYSTEM_PROCESSOR aarch64)
  set(TC_SUFFIX "aarch64_cortex-a53")
  set(CROSS_PREFIX "aarch64-openwrt-linux-musl")
elseif(ARCH STREQUAL "x86_64")
  set(CMAKE_SYSTEM_PROCESSOR x86_64)
  set(TC_SUFFIX "x86_64")
  set(CROSS_PREFIX "x86_64-openwrt-linux-musl")
elseif(ARCH STREQUAL "ramips")
  set(CMAKE_SYSTEM_PROCESSOR mipsel)
  set(TC_SUFFIX "mipsel_24kc")
  set(CROSS_PREFIX "mipsel-openwrt-linux-musl")
else()
  message(FATAL_ERROR "ARCH 必须是 aarch64、x86_64 或 ramips（当前: '${ARCH}'）")
endif()

# 不写死 gcc 版本：SDK 升级后这里不需要改
file(GLOB _tc_dirs "${OPENWRT_SDK_PATH}/staging_dir/toolchain-${TC_SUFFIX}_gcc-*")
list(LENGTH _tc_dirs _tc_count)
if(_tc_count EQUAL 0)
  message(FATAL_ERROR "找不到工具链: ${OPENWRT_SDK_PATH}/staging_dir/toolchain-${TC_SUFFIX}_gcc-*\n"
                      "SDK 与 ARCH=${ARCH} 不匹配？")
endif()
list(GET _tc_dirs 0 TOOLCHAIN_DIR)

set(TOOLCHAIN_PATH "${TOOLCHAIN_DIR}/bin")
set(CMAKE_C_COMPILER "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-gcc")
set(CMAKE_CXX_COMPILER "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-g++")
set(CMAKE_AR "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-ar")
set(CMAKE_RANLIB "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-ranlib")
set(CMAKE_STRIP "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-strip")
set(CMAKE_OBJCOPY "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-objcopy")
set(CMAKE_OBJDUMP "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-objdump")
set(CMAKE_NM "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-nm")
set(CMAKE_LINKER "${TOOLCHAIN_PATH}/${CROSS_PREFIX}-ld")

set(CMAKE_SYSROOT "${OPENWRT_SDK_PATH}/staging_dir/target-${TC_SUFFIX}_musl")

# 强制 find_package / find_path / find_library 只在 Sysroot 里找
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# 让链接器能找到间接依赖的 .so
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,-rpath-link,${CMAKE_SYSROOT}/usr/lib" CACHE STRING "Linker flags" FORCE)

set(CMAKE_C_COMPILER_WORKS 1)
set(CMAKE_CXX_COMPILER_WORKS 1)

set(ENV{STAGING_DIR} "${OPENWRT_SDK_PATH}/staging_dir")
list(APPEND CMAKE_SYSTEM_INCLUDE_PATH "${CMAKE_SYSROOT}/usr/include")
list(APPEND CMAKE_SYSTEM_LIBRARY_PATH "${CMAKE_SYSROOT}/usr/lib")

# vim: set sw=2 ts=2 et:
