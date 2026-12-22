# 主机侧测试。独立于顶层 CMakeLists：测试必须用主机编译器构建，交叉编译的产物跑不了。
#
#   cmake -S tests -B build-tests && cmake --build build-tests && (cd build-tests && ctest)
#
# 或者用 ./tests/run.sh 一条命令搞定。只要求主机有编译器与 sqlite3 开发包，
# 不需要 libubox/libubus（tests/stub/libubus.h 提供空壳类型）。
cmake_minimum_required(VERSION 3.16)
project(tumgrd_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_compile_options(-Wall -Wextra)

find_package(SQLite3 REQUIRED)

set(TUMGRD_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../src)

# db.c / helper.c / log_impl.c 是三个测试共用的底座
add_library(tumgrd_common STATIC
  ${TUMGRD_SRC}/db.c
  ${TUMGRD_SRC}/helper.c
  ${TUMGRD_SRC}/log_impl.c
)
target_include_directories(tumgrd_common PUBLIC
  ${TUMGRD_SRC}
  ${CMAKE_CURRENT_SOURCE_DIR}/stub
)
target_link_libraries(tumgrd_common PUBLIC SQLite::SQLite3)

# 让测试把"默认 IP 检测 URL"指到本机的假服务，这样默认 URL 那条共用探测的路径
# 也进入测试。端口在配置时随机取，降低多个 checkout 同时跑测试时争用的概率
# （不是隔离：同一构建目录下并发运行仍会撞同一个端口）。
string(RANDOM LENGTH 4 ALPHABET 0123456789 _tumgrd_rand)
math(EXPR TUMGRD_TEST_PORT "20000 + ${_tumgrd_rand} % 20000")
message(STATUS "test ip-check port: ${TUMGRD_TEST_PORT}")
# 子进程 deadline 同样在测试里缩到 2s（重试间隔 1s）：runner 的超时路径只有真的杀掉
# 一个卡住的子进程才算被测到，默认的 90s 没法进测试
target_compile_definitions(tumgrd_common PUBLIC
  "TUMGRD_DEFAULT_IP_CHECK_URL=\"http://127.0.0.1:${TUMGRD_TEST_PORT}/\""
  "TUMGRD_TEST_PORT=${TUMGRD_TEST_PORT}"
  "TUMGRD_SUBPROC_TIMEOUT_S=2"
  "TUMGRD_SUBPROC_TIMEOUT_RETRY_S=1"
)

add_library(tumgrd_ipdetect STATIC ${TUMGRD_SRC}/ipdetect.c)
target_link_libraries(tumgrd_ipdetect PUBLIC tumgrd_common)

add_library(tumgrd_reconcile STATIC
  ${TUMGRD_SRC}/reconcile.c
  ${TUMGRD_SRC}/runner.c
)
target_link_libraries(tumgrd_reconcile PUBLIC tumgrd_ipdetect)

# register 的合并/校验逻辑：ubus_if.c 的 handler 直接依赖 libubus，
# 所以这部分抽成了 src/register.c，这里直接编进来测
add_executable(test_register test_register.c ${TUMGRD_SRC}/register.c)
target_link_libraries(test_register PRIVATE tumgrd_ipdetect)
add_test(NAME register COMMAND test_register)

add_library(tumgrd_testutil STATIC fake_http.c)
target_include_directories(tumgrd_testutil PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# 主机测试是非 root：SO_MARK 打不上（EPERM），而 ipdetect 现在把 mark 失败当致命
# 错误。用链接期 --wrap 假装 mark 打上了，否则所有走网络探测的用例都会失败
function(tumgrd_link_no_mark target)
  target_sources(${target} PRIVATE no_mark_shim.c)
  target_link_options(${target} PRIVATE -Wl,--wrap=setsockopt)
endfunction()

enable_testing()

add_executable(test_db test_db.c)
target_link_libraries(test_db PRIVATE tumgrd_common)
add_test(NAME db COMMAND test_db)

add_executable(test_helper test_helper.c)
target_link_libraries(test_helper PRIVATE tumgrd_common)
add_test(NAME helper COMMAND test_helper)

add_executable(test_ipcheck test_ipcheck.c)
target_link_libraries(test_ipcheck PRIVATE tumgrd_ipdetect)
add_test(NAME ipcheck COMMAND test_ipcheck)

add_executable(test_ipresponse test_ipresponse.c)
target_link_libraries(test_ipresponse PRIVATE tumgrd_ipdetect tumgrd_testutil)
tumgrd_link_no_mark(test_ipresponse)
add_test(NAME ipresponse COMMAND test_ipresponse)

add_executable(test_reconcile test_reconcile.c)
target_link_libraries(test_reconcile PRIVATE tumgrd_reconcile tumgrd_testutil)
tumgrd_link_no_mark(test_reconcile)
add_test(NAME reconcile COMMAND test_reconcile)
# 超时用例本身会挂（看门狗坏了就会挂到睡 30s 的假工具自己退出，或者更久）
set_tests_properties(reconcile PROPERTIES TIMEOUT 120)

# ubus_if.c 的策略层：tests/stub 用最小 blobmsg + ubus 桩让它能在主机上编译，
# 测试直接调挂在 ctx.ubus_obj 上的 handler（register/deregister/refresh/status）
add_library(tumgrd_ubus_if STATIC
  ${TUMGRD_SRC}/ubus_if.c
  ${TUMGRD_SRC}/register.c
  stub/fake_ubus.c
)
target_link_libraries(tumgrd_ubus_if PUBLIC tumgrd_reconcile)

add_executable(test_ubus test_ubus.c)
target_link_libraries(test_ubus PRIVATE tumgrd_ubus_if)
tumgrd_link_no_mark(test_ubus)
add_test(NAME ubus COMMAND test_ubus)

# tumgr status 的回归测试（假 ubus + 假 jsonfilter；缺 python3 时以 77 跳过）
add_test(NAME tumgr_status
  COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_tumgr_status.sh ${CMAKE_CURRENT_SOURCE_DIR}/../tumgr
)
set_tests_properties(tumgr_status PROPERTIES SKIP_RETURN_CODE 77)

# tumgr 命令行到 ubus 载荷的回归测试（假 ubus 只记录参数）
add_test(NAME tumgr_cli
  COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test_tumgr_cli.sh ${CMAKE_CURRENT_SOURCE_DIR}/../tumgr
)

# vim: set sw=2 ts=2 et:
