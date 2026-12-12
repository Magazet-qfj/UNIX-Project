/*
 * pool.h - 固定大小线程池
 *
 * 队列有上限，满了 submit 就阻塞，避免任务无限堆积。
 */
#ifndef SIMPLECHAT_POOL_H
#define SIMPLECHAT_POOL_H

#include "simplechat.h"

struct sc_pool;

typedef void (*sc_task_fn)(void *arg);

/* nthreads: 工作线程数；max_queue: 待处理任务上限（<=0 取默认 1024） */
struct sc_pool *sc_pool_create(int nthreads, int max_queue);
void sc_pool_destroy(struct sc_pool *p);
int  sc_pool_submit(struct sc_pool *p, sc_task_fn fn, void *arg);
int  sc_pool_pending(struct sc_pool *p);
int  sc_pool_threads(struct sc_pool *p);

#endif /* SIMPLECHAT_POOL_H */
