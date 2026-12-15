#include "fake_http.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* 父进程先 bind 拿到端口（也就能立刻发现端口被占），再 fork 出服务循环：
 * 子进程继承已 listen 的 socket。 */
pid_t fake_http_start(const char *body, int port, int *port_out, const char *counter_path) {
  struct sockaddr_in addr = {0};
  socklen_t          len  = sizeof(addr);
  int                one  = 1;
  int                fd   = socket(AF_INET, SOCK_STREAM, 0);
  pid_t              pid;
  /* 留出大响应体的空间：ipresponse 要测"地址在 512 字节之后"这类响应 */
  char               response[4096];
  int                response_len;

  if (fd < 0) {
    perror("fake_http: socket");
    return -1;
  }
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

  addr.sin_family      = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port        = htons((uint16_t) port);
  if (bind(fd, (struct sockaddr *) &addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
    perror("fake_http: bind/listen");
    close(fd);
    return -1;
  }
  getsockname(fd, (struct sockaddr *) &addr, &len);
  *port_out = ntohs(addr.sin_port);

  response_len = snprintf(response, sizeof(response),
                          "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s", strlen(body), body);
  /* snprintf 返回的是"需要的长度"，超了就必须拒绝，否则 write() 会读到缓冲区外 */
  if (response_len < 0 || (size_t) response_len >= sizeof(response)) {
    fprintf(stderr, "fake_http: body too long (%d bytes)\n", response_len);
    close(fd);
    return -1;
  }

  pid = fork();
  if (pid < 0) {
    perror("fake_http: fork");
    close(fd);
    return -1;
  }
  if (pid == 0) {
    int counter = -1;

    if (counter_path) {
      counter = open(counter_path, O_WRONLY | O_APPEND | O_CREAT, 0644);
    }
    for (;;) {
      int  client = accept(fd, NULL, NULL);
      char request[1024];

      if (client < 0) {
        continue;
      }
      (void) !read(client, request, sizeof(request));
      {
        size_t sent = 0;

        while (sent < (size_t) response_len) {
          ssize_t n = write(client, response + sent, (size_t) response_len - sent);

          if (n <= 0) {
            break;
          }
          sent += (size_t) n;
        }
      }
      if (counter >= 0) {
        (void) !write(counter, "x", 1);
      }
      close(client);
    }
  }

  /* 父进程不再需要监听 socket：留着会让端口无法重新绑定，restart_server 就会失败 */
  close(fd);

  return pid;
}

int fake_http_count(const char *counter_path) {
  struct stat st;

  if (!counter_path || stat(counter_path, &st) != 0) {
    return 0;
  }

  return (int) st.st_size;
}

void fake_http_stop(pid_t pid) {
  if (pid > 0) {
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
  }
}
