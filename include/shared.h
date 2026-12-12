/*
 * shared.h - 跨进程共享状态
 *
 * prefork 之后每个 worker 只看得见自己的连接，聊天又是全局广播，
 * 所以在线表放共享内存，广播走每个 worker 一条 SysV 队列。
 * 进程间互斥锁用 PTHREAD_PROCESS_SHARED | ROBUST，持锁进程崩溃后可以恢复。
 */
#ifndef SPARROW_SHARED_H
#define SPARROW_SHARED_H

#include "sparrow.h"

#include <pthread.h>
#include <sys/ipc.h>
#include <sys/msg.h>

#define SP_BCAST_TEXT 512
#define SP_MAX_MSG    400          /* 单条聊天正文上限 */

struct sp_client_slot {
    int      used;
    pid_t    pid;                  /* 所属 worker */
    int      worker_idx;
    int      fd;                   /* 在该 worker 内的 fd，仅用于展示 */
    int      uid;
    char     nick[SP_MAX_NICK];
    time_t   login_time;
    time_t   last_active;
    uint64_t msgs_sent;
};

struct sp_shared {
    pthread_mutex_t lock;

    int      shutdown;
    int      worker_count;
    pid_t    worker_pid[SP_MAX_WORKERS];
    int      worker_mq[SP_MAX_WORKERS];
    int      worker_conns[SP_MAX_WORKERS];

    int      active_clients;
    uint64_t msg_seq;              /* 全局消息序号，跨进程递增 */
    uint64_t total_msgs;           /* 全系统聊天消息数 */
    uint64_t total_bytes;          /* sendfile 累计字节 */
    uint64_t dropped_broadcast;    /* 队列满丢弃的广播 */
    uint64_t rejected_clients;     /* 超限被拒的连接 */

    struct sp_client_slot clients[SP_MAX_CLIENTS];
};

/* 跨进程广播报文 */
struct sp_bcast {
    long mtype;                    /* 固定为 1 */
    uint64_t seq;                  /* 全局消息序号 */
    int  origin_slot;              /* 发送者在共享表中的下标，用来跳过自己 */
    char nick[SP_MAX_NICK];
    char text[SP_BCAST_TEXT];
};

/* ---- 共享内存 ---- */
struct sp_shared *sp_shared_create(void);
void sp_shared_destroy(struct sp_shared *s);
int  sp_shared_lock(struct sp_shared *s);
void sp_shared_unlock(struct sp_shared *s);

/* ---- 消息队列 ---- */
int  sp_mq_create(void);
void sp_mq_remove(int qid);
int  sp_mq_send(int qid, const struct sp_bcast *m);   /* 非阻塞，0 成功 */
int  sp_mq_recv(int qid, struct sp_bcast *m);         /* 非阻塞，1 有 / 0 空 */

/* ---- 在线表 ---- */
int  sp_slot_alloc(struct sp_shared *s, pid_t pid, int widx, int fd);
void sp_slot_login(struct sp_shared *s, int slot, const char *nick, int uid);
/* 原子地「查重 + 占用昵称」：成功 0，昵称已被别人占用 -1 */
int  sp_slot_claim(struct sp_shared *s, int slot, const char *nick, int uid);
void sp_slot_free(struct sp_shared *s, int slot);
void sp_slot_touch(struct sp_shared *s, int slot);
int  sp_slot_nicks(struct sp_shared *s, int *count,
                   char nicks[][SP_MAX_NICK], int max);

#endif /* SPARROW_SHARED_H */
