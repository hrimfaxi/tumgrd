/* 主机侧测试用桩：ubus_if.c 只用到这两个宏。 */
#ifndef TUMGRD_TEST_LIBUBOX_UTILS_H
#define TUMGRD_TEST_LIBUBOX_UTILS_H

#include <stddef.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#endif

#ifndef container_of
#define container_of(ptr, type, member) ((type *) ((char *) (ptr) - offsetof(type, member)))
#endif

#endif
