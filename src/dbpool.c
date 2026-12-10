/*
 * dbpool.c - 数据库连接池
 *
 * 特性 6  ：连接池功能实现
 * 特性 13 ：连接池考虑同步机制（每个线程独占一个句柄，池本身用互斥锁保护）
 * 特性 14 ：连接池考虑互斥机制（free 栈 + 条件变量，避免两个线程拿到同一连接）
 */
#include "store.h"

#include <pthread.h>

struct lt_dbpool {
    pthread_mutex_t        lock;
    pthread_cond_t         available;
    struct lt_store_conn  *items;
    int                   *free_stack;
    int                    nfree;
    int                    size;
    int                    in_use;
    int                    closed;
};

struct lt_dbpool *lt_dbpool_create(const char *dsn, int size)
{
    if (size <= 0)
        size = 1;

    struct lt_dbpool *p = calloc(1, sizeof(*p));
    if (p == NULL)
        return NULL;

    p->items      = calloc((size_t)size, sizeof(*p->items));
    p->free_stack = calloc((size_t)size, sizeof(*p->free_stack));
    if (p->items == NULL || p->free_stack == NULL) {
        free(p->items);
        free(p->free_stack);
        free(p);
        return NULL;
    }

    pthread_mutex_init(&p->lock, NULL);
    pthread_cond_init(&p->available, NULL);
    p->size = size;

    for (int i = 0; i < size; i++) {
        p->items[i].id = i;
        if (lt_store_conn_open(&p->items[i], dsn) < 0) {
            log_error("连接池：第 %d 个连接初始化失败", i);
            for (int j = 0; j < i; j++)
                lt_store_conn_close(&p->items[j]);
            pthread_mutex_destroy(&p->lock);
            pthread_cond_destroy(&p->available);
            free(p->items);
            free(p->free_stack);
            free(p);
            return NULL;
        }
        p->free_stack[p->nfree++] = i;
    }
    return p;
}

struct lt_store_conn *lt_dbpool_acquire(struct lt_dbpool *p, int timeout_ms)
{
    if (p == NULL)
        return NULL;

    pthread_mutex_lock(&p->lock);
    if (p->nfree == 0 && !p->closed && timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec  += timeout_ms / 1000;
        ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        while (p->nfree == 0 && !p->closed) {
            if (pthread_cond_timedwait(&p->available, &p->lock, &ts) != 0)
                break;
        }
    }
    if (p->nfree == 0 || p->closed) {
        pthread_mutex_unlock(&p->lock);
        return NULL;
    }

    int idx = p->free_stack[--p->nfree];
    p->in_use++;
    struct lt_store_conn *c = &p->items[idx];
    c->last_used_ms = (time_t)lt_now_ms();
    pthread_mutex_unlock(&p->lock);
    return c;
}

void lt_dbpool_release(struct lt_dbpool *p, struct lt_store_conn *c)
{
    if (p == NULL || c == NULL)
        return;

    pthread_mutex_lock(&p->lock);
    if (c->id >= 0 && c->id < p->size && p->nfree < p->size) {
        p->free_stack[p->nfree++] = c->id;
        p->in_use--;
        pthread_cond_signal(&p->available);
    }
    pthread_mutex_unlock(&p->lock);
}

int lt_dbpool_capacity(struct lt_dbpool *p) { return (p != NULL) ? p->size : 0; }

int lt_dbpool_in_use(struct lt_dbpool *p)
{
    if (p == NULL)
        return 0;
    pthread_mutex_lock(&p->lock);
    int n = p->in_use;
    pthread_mutex_unlock(&p->lock);
    return n;
}

void lt_dbpool_destroy(struct lt_dbpool *p)
{
    if (p == NULL)
        return;

    pthread_mutex_lock(&p->lock);
    p->closed = 1;
    pthread_cond_broadcast(&p->available);
    pthread_mutex_unlock(&p->lock);

    for (int i = 0; i < p->size; i++)
        lt_store_conn_close(&p->items[i]);

    pthread_mutex_destroy(&p->lock);
    pthread_cond_destroy(&p->available);
    free(p->items);
    free(p->free_stack);
    free(p);
}
