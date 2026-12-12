/*
 * pool.c - 线程池实现
 */
#include "pool.h"

#include <pthread.h>

struct sc_task {
    struct sc_task *next;
    sc_task_fn      fn;
    void           *arg;
};

struct sc_pool {
    pthread_mutex_t lock;
    pthread_cond_t  not_empty;
    pthread_cond_t  not_full;

    struct sc_task *head;
    struct sc_task *tail;
    int             nqueued;
    int             max_queue;
    int             nthreads;
    int             stop;

    pthread_t      *tids;
    long            done_count;
};

static void *pool_worker(void *arg)
{
    struct sc_pool *p = arg;
    pthread_mutex_lock(&p->lock);

    for (;;) {
        while (p->head == NULL && !p->stop)
            pthread_cond_wait(&p->not_empty, &p->lock);

        if (p->head == NULL && p->stop)
            break;

        struct sc_task *t = p->head;
        p->head = t->next;
        if (p->head == NULL)
            p->tail = NULL;
        p->nqueued--;
        pthread_cond_signal(&p->not_full);
        pthread_mutex_unlock(&p->lock);

        t->fn(t->arg);
        free(t);

        pthread_mutex_lock(&p->lock);
        p->done_count++;
    }

    pthread_mutex_unlock(&p->lock);
    return NULL;
}

struct sc_pool *sc_pool_create(int nthreads, int max_queue)
{
    if (nthreads <= 0)
        nthreads = 1;
    if (max_queue <= 0)
        max_queue = 1024;

    struct sc_pool *p = calloc(1, sizeof(*p));
    if (p == NULL)
        return NULL;

    p->tids = calloc((size_t)nthreads, sizeof(pthread_t));
    if (p->tids == NULL) {
        free(p);
        return NULL;
    }

    pthread_mutex_init(&p->lock, NULL);
    pthread_cond_init(&p->not_empty, NULL);
    pthread_cond_init(&p->not_full, NULL);
    p->nthreads  = nthreads;
    p->max_queue = max_queue;

    for (int i = 0; i < nthreads; i++) {
        if (pthread_create(&p->tids[i], NULL, pool_worker, p) != 0) {
            p->nthreads = i;
            sc_pool_destroy(p);
            return NULL;
        }
    }
    return p;
}

int sc_pool_submit(struct sc_pool *p, sc_task_fn fn, void *arg)
{
    if (p == NULL || fn == NULL)
        return -1;

    struct sc_task *t = malloc(sizeof(*t));
    if (t == NULL)
        return -1;
    t->fn  = fn;
    t->arg = arg;
    t->next = NULL;

    pthread_mutex_lock(&p->lock);
    while (p->nqueued >= p->max_queue && !p->stop)
        pthread_cond_wait(&p->not_full, &p->lock);

    if (p->stop) {
        pthread_mutex_unlock(&p->lock);
        free(t);
        return -1;
    }

    if (p->tail == NULL)
        p->head = t;
    else
        p->tail->next = t;
    p->tail = t;
    p->nqueued++;
    pthread_cond_signal(&p->not_empty);
    pthread_mutex_unlock(&p->lock);
    return 0;
}

int sc_pool_pending(struct sc_pool *p)
{
    if (p == NULL)
        return 0;
    pthread_mutex_lock(&p->lock);
    int n = p->nqueued;
    pthread_mutex_unlock(&p->lock);
    return n;
}

int sc_pool_threads(struct sc_pool *p) { return (p != NULL) ? p->nthreads : 0; }

void sc_pool_destroy(struct sc_pool *p)
{
    if (p == NULL)
        return;

    pthread_mutex_lock(&p->lock);
    p->stop = 1;
    pthread_cond_broadcast(&p->not_empty);
    pthread_cond_broadcast(&p->not_full);
    pthread_mutex_unlock(&p->lock);

    for (int i = 0; i < p->nthreads; i++)
        pthread_join(p->tids[i], NULL);

    struct sc_task *t = p->head;
    while (t != NULL) {
        struct sc_task *next = t->next;
        free(t);
        t = next;
    }

    pthread_mutex_destroy(&p->lock);
    pthread_cond_destroy(&p->not_empty);
    pthread_cond_destroy(&p->not_full);
    free(p->tids);
    free(p);
}
