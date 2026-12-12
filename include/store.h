/*
 * store.h - 存储后端接口 + 数据库连接池
 *
 * 后端二选一：store_sqlite.c 用 SQLite3，store_mem.c 用内存降级。
 * sqlite3 句柄不是线程安全的，由连接池保证同一时刻只有一个线程用它。
 */
#ifndef SIMPLECHAT_STORE_H
#define SIMPLECHAT_STORE_H

#include "simplechat.h"

#define SC_MSG_TEXT_MAX 1024

struct sc_msg_row {
    char   nick[SC_MAX_NICK];
    char   text[SC_MSG_TEXT_MAX];
    time_t ts;
};

struct sc_store_conn {
    void  *impl;
    int    id;
    time_t last_used_ms;
};

/* ---------- 后端实现需要提供的 5 个函数 ---------- */
int  sc_store_conn_open(struct sc_store_conn *c, const char *dsn);
void sc_store_conn_close(struct sc_store_conn *c);
int  sc_store_login(struct sc_store_conn *c, const char *nick, int *uid);
int  sc_store_save_msg(struct sc_store_conn *c, int uid,
                       const char *nick, const char *text);
/* 返回实际条数；rows 按时间正序排列 */
int  sc_store_recent(struct sc_store_conn *c, int limit,
                     struct sc_msg_row *rows, int maxrows);

/* ---------- 连接池 ---------- */
struct sc_dbpool;

struct sc_dbpool *sc_dbpool_create(const char *dsn, int size);
void  sc_dbpool_destroy(struct sc_dbpool *p);
/* 取一个连接，超时返回 NULL */
struct sc_store_conn *sc_dbpool_acquire(struct sc_dbpool *p, int timeout_ms);
void  sc_dbpool_release(struct sc_dbpool *p, struct sc_store_conn *c);
int   sc_dbpool_capacity(struct sc_dbpool *p);
int   sc_dbpool_in_use(struct sc_dbpool *p);

#endif /* SIMPLECHAT_STORE_H */
