/*
 * store.h - 存储后端接口 + 数据库连接池
 *
 * 两种后端实现（编译期二选一）：
 *   store_sqlite.c  : SQLite3，多连接并发（WAL + busy_timeout）
 *   store_mem.c     : 纯内存降级实现，不依赖任何三方库
 *
 * 连接池的意义：sqlite3* 句柄不是线程安全的（NOMUTEX 模式下），
 * 让每个工作线程独占一个连接、用完归还，既避免竞态又避免频繁打开文件。
 */
#ifndef LANTALK_STORE_H
#define LANTALK_STORE_H

#include "lantalk.h"

#define LT_MSG_TEXT_MAX 1024

struct lt_msg_row {
    char   nick[LT_MAX_NICK];
    char   text[LT_MSG_TEXT_MAX];
    time_t ts;
};

struct lt_store_conn {
    void  *impl;
    int    id;
    time_t last_used_ms;
};

/* ---------- 后端实现需要提供的 5 个函数 ---------- */
int  lt_store_conn_open(struct lt_store_conn *c, const char *dsn);
void lt_store_conn_close(struct lt_store_conn *c);
int  lt_store_login(struct lt_store_conn *c, const char *nick, int *uid);
int  lt_store_save_msg(struct lt_store_conn *c, int uid,
                       const char *nick, const char *text);
/* 返回实际条数；rows 按时间正序排列 */
int  lt_store_recent(struct lt_store_conn *c, int limit,
                     struct lt_msg_row *rows, int maxrows);

/* ---------- 连接池 ---------- */
struct lt_dbpool;

struct lt_dbpool *lt_dbpool_create(const char *dsn, int size);
void  lt_dbpool_destroy(struct lt_dbpool *p);
/* 取一个连接，超时返回 NULL */
struct lt_store_conn *lt_dbpool_acquire(struct lt_dbpool *p, int timeout_ms);
void  lt_dbpool_release(struct lt_dbpool *p, struct lt_store_conn *c);
int   lt_dbpool_capacity(struct lt_dbpool *p);
int   lt_dbpool_in_use(struct lt_dbpool *p);

#endif /* LANTALK_STORE_H */
