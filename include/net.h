/*
 * net.h - 套接字基础设施：监听、非阻塞、连接、带超时的读写
 */
#ifndef LANTALK_NET_H
#define LANTALK_NET_H

#include "lantalk.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>

/* 创建监听套接字；reuseport!=0 时额外设置 SO_REUSEPORT（prefork 负载分担） */
int lt_tcp_listen(const char *bind_addr, int port, int backlog,
                  int reuseport, char *err, size_t errlen);

int lt_set_nonblock(int fd);
int lt_set_cloexec(int fd);
int lt_set_nodelay(int fd);

/* 同步阻塞连接，timeout_ms<=0 表示一直等 */
int lt_tcp_connect(const char *host, int port, int timeout_ms,
                   char *err, size_t errlen);

const char *lt_sock_ntop(const struct sockaddr *sa, socklen_t salen,
                         char *buf, size_t buflen);

/* 阻塞读满 n 字节 / 写满 n 字节，返回实际字节数（0 表示对端关闭，-1 表示出错） */
ssize_t lt_read_full(int fd, void *buf, size_t n);
ssize_t lt_write_full(int fd, const void *buf, size_t n);

/* 读一行（阻塞，带长度上限），返回长度（不含 \n），-1 出错，0 对端关闭 */
ssize_t lt_read_line(int fd, char *buf, size_t cap);

#endif /* LANTALK_NET_H */
