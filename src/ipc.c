/*
 * ipc.c - 共享内存 + SysV 消息队列
 */
#include "shared.h"

#include <sys/mman.h>
#include <fcntl.h>

/* ================= 共享内存 ================= */

struct lt_shared *lt_shared_create(void)
{
    struct lt_shared *s = mmap(NULL, sizeof(*s), PROT_READ | PROT_WRITE,
                               MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (s == MAP_FAILED) {
        log_error("mmap 共享内存失败: %s", strerror(errno));
        return NULL;
    }
    memset(s, 0, sizeof(*s));

    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
#ifdef PTHREAD_MUTEX_ROBUST
    pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
#endif
    int rc = pthread_mutex_init(&s->lock, &attr);
    pthread_mutexattr_destroy(&attr);
    if (rc != 0) {
        log_error("初始化进程共享互斥锁失败: %s", strerror(rc));
        munmap(s, sizeof(*s));
        return NULL;
    }
    return s;
}

void lt_shared_destroy(struct lt_shared *s)
{
    if (s == NULL)
        return;
    pthread_mutex_destroy(&s->lock);
    munmap(s, sizeof(*s));
}

int lt_shared_lock(struct lt_shared *s)
{
    int rc = pthread_mutex_lock(&s->lock);
#ifdef PTHREAD_MUTEX_ROBUST
    if (rc == EOWNERDEAD) {
        /* 上一个持锁进程崩了，把锁恢复成可用状态 */
        pthread_mutex_consistent(&s->lock);
        log_warn("检测到持锁进程异常退出，已修复共享锁");
        return 0;
    }
#endif
    return (rc == 0) ? 0 : -1;
}

void lt_shared_unlock(struct lt_shared *s)
{
    pthread_mutex_unlock(&s->lock);
}

/* ================= 消息队列 ================= */

int lt_mq_create(void)
{
    int qid = msgget(IPC_PRIVATE, IPC_CREAT | 0666);
    if (qid < 0)
        log_error("msgget 失败: %s", strerror(errno));
    return qid;
}

void lt_mq_remove(int qid)
{
    if (qid >= 0 && msgctl(qid, IPC_RMID, NULL) < 0)
        log_warn("msgctl(IPC_RMID, %d) 失败: %s", qid, strerror(errno));
}

int lt_mq_send(int qid, const struct lt_bcast *m)
{
    if (qid < 0)
        return -1;
    /* 非阻塞：某个 worker 的队列满了就丢，绝不拖住发送方 */
    if (msgsnd(qid, m, sizeof(*m) - sizeof(long), IPC_NOWAIT) < 0)
        return -1;
    return 0;
}

int lt_mq_recv(int qid, struct lt_bcast *m)
{
    if (qid < 0)
        return 0;
    ssize_t n = msgrcv(qid, m, sizeof(*m) - sizeof(long), 0,
                       IPC_NOWAIT | MSG_NOERROR);
    if (n < 0)
        return 0;
    return 1;
}

/* ================= 在线表 ================= */

int lt_slot_alloc(struct lt_shared *s, pid_t pid, int widx, int fd)
{
    if (lt_shared_lock(s) < 0)
        return -1;

    int slot = -1;
    for (int i = 0; i < LT_MAX_CLIENTS; i++) {
        if (!s->clients[i].used) {
            slot = i;
            break;
        }
    }
    if (slot >= 0) {
        struct lt_client_slot *c = &s->clients[slot];
        memset(c, 0, sizeof(*c));
        c->used       = 1;
        c->pid        = pid;
        c->worker_idx = widx;
        c->fd         = fd;
        c->login_time = time(NULL);
        c->last_active = c->login_time;
        s->active_clients++;
        if (widx >= 0 && widx < LT_MAX_WORKERS)
            s->worker_conns[widx]++;
    }
    lt_shared_unlock(s);
    return slot;
}

void lt_slot_login(struct lt_shared *s, int slot, const char *nick, int uid)
{
    if (slot < 0 || slot >= LT_MAX_CLIENTS)
        return;
    if (lt_shared_lock(s) < 0)
        return;
    lt_strlcpy(s->clients[slot].nick, nick, sizeof(s->clients[slot].nick));
    s->clients[slot].uid = uid;
    s->clients[slot].last_active = time(NULL);
    lt_shared_unlock(s);
}

void lt_slot_free(struct lt_shared *s, int slot)
{
    if (slot < 0 || slot >= LT_MAX_CLIENTS)
        return;
    if (lt_shared_lock(s) < 0)
        return;
    if (s->clients[slot].used) {
        int widx = s->clients[slot].worker_idx;
        if (widx >= 0 && widx < LT_MAX_WORKERS && s->worker_conns[widx] > 0)
            s->worker_conns[widx]--;
        s->active_clients--;
        if (s->active_clients < 0)
            s->active_clients = 0;
        memset(&s->clients[slot], 0, sizeof(s->clients[slot]));
    }
    lt_shared_unlock(s);
}

void lt_slot_touch(struct lt_shared *s, int slot)
{
    if (slot < 0 || slot >= LT_MAX_CLIENTS)
        return;
    if (lt_shared_lock(s) < 0)
        return;
    if (s->clients[slot].used)
        s->clients[slot].last_active = time(NULL);
    lt_shared_unlock(s);
}

int lt_slot_nicks(struct lt_shared *s, int *count,
                  char nicks[][LT_MAX_NICK], int max)
{
    int n = 0;
    if (lt_shared_lock(s) < 0) {
        *count = 0;
        return 0;
    }
    for (int i = 0; i < LT_MAX_CLIENTS && n < max; i++) {
        if (s->clients[i].used && s->clients[i].nick[0] != '\0') {
            lt_strlcpy(nicks[n], s->clients[i].nick, LT_MAX_NICK);
            n++;
        }
    }
    lt_shared_unlock(s);
    *count = n;
    return n;
}

int lt_slot_claim(struct lt_shared *s, int slot, const char *nick, int uid)
{
    if (slot < 0 || slot >= LT_MAX_CLIENTS)
        return -1;
    if (lt_shared_lock(s) < 0)
        return -1;

    int dup = 0;
    for (int i = 0; i < LT_MAX_CLIENTS; i++) {
        if (i != slot && s->clients[i].used &&
            s->clients[i].nick[0] != '\0' &&
            strcmp(s->clients[i].nick, nick) == 0) {
            dup = 1;
            break;
        }
    }
    if (!dup) {
        lt_strlcpy(s->clients[slot].nick, nick, sizeof(s->clients[slot].nick));
        s->clients[slot].uid = uid;
        s->clients[slot].last_active = time(NULL);
    }
    lt_shared_unlock(s);
    return dup ? -1 : 0;
}
