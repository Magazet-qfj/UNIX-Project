/*
 * server.h - 服务端入口
 */
#ifndef SIMPLECHAT_SERVER_H
#define SIMPLECHAT_SERVER_H

#include "simplechat.h"
#include "shared.h"

/* prefork 主进程：建监听套接字、维护进程池、收发信号、清理 IPC */
int sc_master_run(struct sc_config *cfg);

/* 单个 worker：epoll 事件循环 + 线程池 + 连接池 */
int sc_worker_main(struct sc_config *cfg, struct sc_shared *shm,
                   int widx, int listen_fd);

/* 同步阻塞版服务器，每连接一线程，用来和 epoll 版对比 */
int sc_sync_server_run(struct sc_config *cfg);

#endif /* SIMPLECHAT_SERVER_H */
