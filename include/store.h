/*
 * store.h - 存储后端接口 + 数据库连接池
 *
 * 后端二选一：store_sqlite.c 用 SQLite3，store_mem.c 用内存降级。
 * sqlite3 句柄不是线程安全的，由连接池保证同一时刻只有一个线程用它。
 */
#ifndef SPARROW_STORE_H
#define SPARROW_STORE_H

#include "sparrow.h"

#define SP_MSG_TEXT_MAX 1024

struct sp_msg_row {
    char   nick[SP_MAX_NICK];
    char   text[SP_MSG_TEXT_MAX];
    time_t ts;
};

struct sp_store_conn {
    void  *impl;
    int    id;
    time_t last_used_ms;
};

/* ---------- 后端实现需要提供的 5 个函数 ---------- */
int  sp_store_conn_open(struct sp_store_conn *c, const char *dsn);
void sp_store_conn_close(struct sp_store_conn *c);
int  sp_store_login(struct sp_store_conn *c, const char *nick, int *uid);
int  sp_store_save_msg(struct sp_store_conn *c, int uid,
                       const char *nick, const char *text);
/* 返回实际条数；rows 按时间正序排列 */
int  sp_store_recent(struct sp_store_conn *c, int limit,
                     struct sp_msg_row *rows, int maxrows);

/* ---------- 连接池 ---------- */
struct sp_dbpool;

struct sp_dbpool *sp_dbpool_create(const char *dsn, int size);
void  sp_dbpool_destroy(struct sp_dbpool *p);
/* 取一个连接，超时返回 NULL */
struct sp_store_conn *sp_dbpool_acquire(struct sp_dbpool *p, int timeout_ms);
void  sp_dbpool_release(struct sp_dbpool *p, struct sp_store_conn *c);
int   sp_dbpool_capacity(struct sp_dbpool *p);
int   sp_dbpool_in_use(struct sp_dbpool *p);

#endif /* SPARROW_STORE_H */
