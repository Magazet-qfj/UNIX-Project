/*
 * shared.h - 跨进程共享状态（mmap 共享内存 + SysV 消息队列）
 *
 * 为什么需要它：
 *   prefork 之后每个 worker 只看得见自己进程里的连接，但聊天是全局广播。
 *   于是用一块 MAP_SHARED|MAP_ANONYMOUS 内存记录「谁在线」，
 *   用每个 worker 一条 SysV 消息队列做跨进程广播（实验三的知识点）。
 *
 * 进程间互斥：pthread_mutex 设 PTHREAD_PROCESS_SHARED + ROBUST，
 * 万一某个 worker 持锁时崩溃，下一个加锁者会得到 EOWNERDEAD 并修复。
 */
#ifndef LANTALK_SHARED_H
#define LANTALK_SHARED_H

#include "lantalk.h"

#include <pthread.h>
#include <sys/ipc.h>
#include <sys/msg.h>

#define LT_BCAST_TEXT 512
#define LT_MAX_MSG    400          /* 单条聊天正文上限 */

struct lt_client_slot {
    int      used;
    pid_t    pid;                  /* 所属 worker */
    int      worker_idx;
    int      fd;                   /* 在该 worker 内的 fd，仅用于展示 */
    int      uid;
    char     nick[LT_MAX_NICK];
    time_t   login_time;
    time_t   last_active;
    uint64_t msgs_sent;
};

struct lt_shared {
    pthread_mutex_t lock;

    int      shutdown;
    int      worker_count;
    pid_t    worker_pid[LT_MAX_WORKERS];
    int      worker_mq[LT_MAX_WORKERS];
    int      worker_conns[LT_MAX_WORKERS];

    int      active_clients;
    uint64_t total_msgs;           /* 全系统聊天消息数 */
    uint64_t total_bytes;          /* sendfile 累计字节 */
    uint64_t dropped_broadcast;    /* 队列满丢弃的广播 */
    uint64_t rejected_clients;     /* 超限被拒的连接 */

    struct lt_client_slot clients[LT_MAX_CLIENTS];
};

/* 跨进程广播报文（消息队列里的一条消息） */
struct lt_bcast {
    long mtype;                    /* 固定为 1 */
    int  origin_slot;              /* 发送者在共享表中的下标，用来跳过自己 */
    char nick[LT_MAX_NICK];
    char text[LT_BCAST_TEXT];
};

/* ---- 共享内存 ---- */
struct lt_shared *lt_shared_create(void);
void lt_shared_destroy(struct lt_shared *s);
int  lt_shared_lock(struct lt_shared *s);
void lt_shared_unlock(struct lt_shared *s);

/* ---- 消息队列 ---- */
int  lt_mq_create(void);
void lt_mq_remove(int qid);
int  lt_mq_send(int qid, const struct lt_bcast *m);   /* 非阻塞，0 成功 */
int  lt_mq_recv(int qid, struct lt_bcast *m);         /* 非阻塞，1 有 / 0 空 */

/* ---- 在线表 ---- */
int  lt_slot_alloc(struct lt_shared *s, pid_t pid, int widx, int fd);
void lt_slot_login(struct lt_shared *s, int slot, const char *nick, int uid);
/* 原子地「查重 + 占用昵称」：成功 0，昵称已被别人占用 -1 */
int  lt_slot_claim(struct lt_shared *s, int slot, const char *nick, int uid);
void lt_slot_free(struct lt_shared *s, int slot);
void lt_slot_touch(struct lt_shared *s, int slot);
int  lt_slot_nicks(struct lt_shared *s, int *count,
                   char nicks[][LT_MAX_NICK], int max);

#endif /* LANTALK_SHARED_H */
