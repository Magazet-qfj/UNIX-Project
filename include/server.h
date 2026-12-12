/*
 * server.h - 服务端入口
 */
#ifndef SPARROW_SERVER_H
#define SPARROW_SERVER_H

#include "sparrow.h"
#include "shared.h"

/* prefork 主进程：建监听套接字、维护进程池、收发信号、清理 IPC */
int sp_master_run(struct sp_config *cfg);

/* 单个 worker：epoll 事件循环 + 线程池 + 连接池 */
int sp_worker_main(struct sp_config *cfg, struct sp_shared *shm,
                   int widx, int listen_fd);

/* 同步阻塞版服务器，每连接一线程，用来和 epoll 版对比 */
int sp_sync_server_run(struct sp_config *cfg);

#endif /* SPARROW_SERVER_H */
