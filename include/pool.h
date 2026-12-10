/*
 * pool.h - 固定大小线程池（任务队列 + 互斥锁 + 条件变量）
 *
 * 队列有上限，满了 submit 就阻塞，避免任务无限堆积。
 */
#ifndef LANTALK_POOL_H
#define LANTALK_POOL_H

#include "lantalk.h"

struct lt_pool;

typedef void (*lt_task_fn)(void *arg);

/* nthreads: 工作线程数；max_queue: 待处理任务上限（<=0 取默认 1024） */
struct lt_pool *lt_pool_create(int nthreads, int max_queue);
void lt_pool_destroy(struct lt_pool *p);
int  lt_pool_submit(struct lt_pool *p, lt_task_fn fn, void *arg);
int  lt_pool_pending(struct lt_pool *p);
int  lt_pool_threads(struct lt_pool *p);

#endif /* LANTALK_POOL_H */
