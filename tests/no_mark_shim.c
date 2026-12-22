/* 主机侧测试以非 root 运行：SO_MARK 需要 CAP_NET_ADMIN（或 CAP_NET_RAW），
 * setsockopt 会 EPERM。ipdetect 在 mark 打不上时故意让探测失败（否则探测可能走
 * 隧道，把隧道出口地址当成 WAN 地址应用下去），所以测试用链接期 --wrap 假装
 * mark 打上了，否则网络探测路径一条都测不到。 */
#include <errno.h>
#include <stdlib.h>
#include <sys/socket.h>

#ifndef SO_MARK
#define SO_MARK 36
#endif

int __real_setsockopt(int sockfd, int level, int optname, const void *optval, socklen_t optlen);

int __wrap_setsockopt(int sockfd, int level, int optname, const void *optval, socklen_t optlen) {
  int rc;

  /* 设了 TUMGRD_TEST_SO_MARK_FAIL 就模拟 EPERM：不能依赖真实调用失败，
   * 以 root 跑测试（容器里很常见）时 SO_MARK 是真能打上的 */
  if (level == SOL_SOCKET && optname == SO_MARK && getenv("TUMGRD_TEST_SO_MARK_FAIL")) {
    errno = EPERM;
    return -1;
  }

  rc = __real_setsockopt(sockfd, level, optname, optval, optlen);

  if (rc < 0 && level == SOL_SOCKET && optname == SO_MARK && errno == EPERM) {
    return 0;
  }

  return rc;
}
