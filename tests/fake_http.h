#pragma once

#include <sys/types.h>

/* 起一个只回固定 body 的假 HTTP 服务，用于 IP 检测相关的测试。
 * port 传 0 表示让内核挑一个，实际端口写入 *port_out。
 * counter_path 非 NULL 时，每收到一个请求就往该文件追加一个字节。
 * 成功返回子进程 pid，失败返回 -1（不退出进程，调用方负责清理）。 */
pid_t fake_http_start(const char *body, int port, int *port_out, const char *counter_path);

void fake_http_stop(pid_t pid);

/* 已收到的请求数（counter_path 不存在时为 0） */
int fake_http_count(const char *counter_path);
