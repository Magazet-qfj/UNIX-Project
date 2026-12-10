/*
 * store_sqlite.c - SQLite3 存储后端
 *
 * 每个连接池成员持有一个独立的 sqlite3* 句柄（NOMUTEX），
 * 由使用它的线程独占；库文件启用 WAL 与 busy_timeout，
 * 多个 worker 进程同时写入也不会互相阻塞到死。
 */
#include "store.h"

#include <sqlite3.h>

struct sqlite_impl {
    sqlite3 *db;
};

/*
 * 多个 worker 同时启动时，WAL 切换和建表会短暂抢写锁。
 * 这里退避重试几次：失败大概率只是“别人正在做同一件事”，
 * 不该让 worker 直接退出（退出会被 master 拉起，白白抖动一次）。
 */
static int sql_exec_retry(sqlite3 *db, const char *sql, int tries)
{
    for (int i = 0; i < tries; i++) {
        char *errmsg = NULL;
        int rc = sqlite3_exec(db, sql, NULL, NULL, &errmsg);
        if (rc == SQLITE_OK)
            return 0;
        sqlite3_free(errmsg);
        usleep(200 * 1000);
    }
    return -1;
}

int lt_store_conn_open(struct lt_store_conn *c, const char *dsn)
{
    struct sqlite_impl *im = calloc(1, sizeof(*im));
    if (im == NULL)
        return -1;

    int rc = sqlite3_open_v2(dsn, &im->db,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                             SQLITE_OPEN_NOMUTEX, NULL);
    if (rc != SQLITE_OK) {
        log_error("打开数据库 %s 失败: %s", dsn, sqlite3_errmsg(im->db));
        sqlite3_close(im->db);
        free(im);
        return -1;
    }

    sqlite3_busy_timeout(im->db, 5000);

    /* WAL 是数据库级设置，谁先设上都算数；实在设不上也继续跑 */
    if (sql_exec_retry(im->db, "PRAGMA journal_mode=WAL;", 5) < 0)
        log_warn("启用 WAL 失败，保留当前日志模式");

    if (sql_exec_retry(im->db, "PRAGMA synchronous=NORMAL;", 3) < 0 ||
        sql_exec_retry(im->db,
                 "CREATE TABLE IF NOT EXISTS users ("
                 "  id        INTEGER PRIMARY KEY AUTOINCREMENT,"
                 "  nick      TEXT UNIQUE NOT NULL,"
                 "  created_at INTEGER NOT NULL);", 5) < 0 ||
        sql_exec_retry(im->db,
                 "CREATE TABLE IF NOT EXISTS messages ("
                 "  id   INTEGER PRIMARY KEY AUTOINCREMENT,"
                 "  uid  INTEGER NOT NULL,"
                 "  nick TEXT NOT NULL,"
                 "  text TEXT NOT NULL,"
                 "  ts   INTEGER NOT NULL);", 5) < 0 ||
        sql_exec_retry(im->db,
                 "CREATE INDEX IF NOT EXISTS idx_messages_id ON messages(id);", 5)
            < 0) {
        sqlite3_close(im->db);
        free(im);
        return -1;
    }

    c->impl = im;
    return 0;
}

void lt_store_conn_close(struct lt_store_conn *c)
{
    if (c == NULL || c->impl == NULL)
        return;
    struct sqlite_impl *im = c->impl;
    sqlite3_close(im->db);
    free(im);
    c->impl = NULL;
}

int lt_store_login(struct lt_store_conn *c, const char *nick, int *uid)
{
    struct sqlite_impl *im = c->impl;
    sqlite3_stmt *st = NULL;

    if (sqlite3_prepare_v2(im->db,
                           "INSERT OR IGNORE INTO users(nick, created_at) "
                           "VALUES(?, ?);",
                           -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, nick, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, (sqlite3_int64)time(NULL));
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE)
        return -1;

    if (sqlite3_prepare_v2(im->db, "SELECT id FROM users WHERE nick = ?;",
                           -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, nick, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(st);
    if (rc == SQLITE_ROW)
        *uid = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return (rc == SQLITE_ROW) ? 0 : -1;
}

int lt_store_save_msg(struct lt_store_conn *c, int uid,
                      const char *nick, const char *text)
{
    struct sqlite_impl *im = c->impl;
    sqlite3_stmt *st = NULL;

    if (sqlite3_prepare_v2(im->db,
                           "INSERT INTO messages(uid, nick, text, ts) "
                           "VALUES(?, ?, ?, ?);",
                           -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_int(st, 1, uid);
    sqlite3_bind_text(st, 2, nick, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, text, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 4, (sqlite3_int64)time(NULL));

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

int lt_store_recent(struct lt_store_conn *c, int limit,
                    struct lt_msg_row *rows, int maxrows)
{
    struct sqlite_impl *im = c->impl;
    sqlite3_stmt *st = NULL;

    if (limit > maxrows)
        limit = maxrows;
    if (limit <= 0)
        return 0;

    if (sqlite3_prepare_v2(im->db,
                           "SELECT nick, text, ts FROM messages "
                           "ORDER BY id DESC LIMIT ?;",
                           -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_int(st, 1, limit);

    int n = 0;
    while (sqlite3_step(st) == SQLITE_ROW && n < maxrows) {
        const unsigned char *nick = sqlite3_column_text(st, 0);
        const unsigned char *text = sqlite3_column_text(st, 1);
        lt_strlcpy(rows[n].nick, nick ? (const char *)nick : "?",
                   sizeof(rows[n].nick));
        lt_strlcpy(rows[n].text, text ? (const char *)text : "",
                   sizeof(rows[n].text));
        rows[n].ts = (time_t)sqlite3_column_int64(st, 2);
        n++;
    }
    sqlite3_finalize(st);

    /* 查询是倒序，翻回正序，让界面先看到旧消息 */
    for (int i = 0; i < n / 2; i++) {
        struct lt_msg_row tmp = rows[i];
        rows[i] = rows[n - 1 - i];
        rows[n - 1 - i] = tmp;
    }
    return n;
}
