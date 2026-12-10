/*
 * pool.h - 固定大小线程池（任务队列 + 互斥锁 + 条件变量）
 *
 * 设计要点：
 *   - 有界队列：队列满时 submit 阻塞，形成背压，避免内存被无限吃掉；
 *   - 生产者/消费者各配一个条件变量 not_full / not_empty；
 *   - destroy 时置位 stop 并 broadcast，等待所有线程退出。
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
