/*
 * pool.h - 固定大小线程池
 *
 * 队列有上限，满了 submit 就阻塞，避免任务无限堆积。
 */
#ifndef SPARROW_POOL_H
#define SPARROW_POOL_H

#include "sparrow.h"

struct sp_pool;

typedef void (*sp_task_fn)(void *arg);

/* nthreads: 工作线程数；max_queue: 待处理任务上限（<=0 取默认 1024） */
struct sp_pool *sp_pool_create(int nthreads, int max_queue);
void sp_pool_destroy(struct sp_pool *p);
int  sp_pool_submit(struct sp_pool *p, sp_task_fn fn, void *arg);
int  sp_pool_pending(struct sp_pool *p);
int  sp_pool_threads(struct sp_pool *p);

#endif /* SPARROW_POOL_H */
