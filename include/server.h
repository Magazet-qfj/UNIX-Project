/*
 * server.h - 服务端入口（master / worker / 同步对比服务器）
 */
#ifndef LANTALK_SERVER_H
#define LANTALK_SERVER_H

#include "lantalk.h"
#include "shared.h"

/* prefork 主进程：建监听套接字、维护进程池、收发信号、清理 IPC */
int lt_master_run(struct lt_config *cfg);

/* 单个 worker：epoll 事件循环 + 线程池 + 连接池 */
int lt_worker_main(struct lt_config *cfg, struct lt_shared *shm,
                   int widx, int listen_fd);

/* 同步阻塞版服务器（每连接一线程），用来和 epoll 版对比 */
int lt_sync_server_run(struct lt_config *cfg);

#endif /* LANTALK_SERVER_H */
