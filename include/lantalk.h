/*
 * lantalk.h - LanTalk 公共定义：配置、日志、时间与字符串工具
 *
 * LanTalk: 多进程 + 多线程 + epoll + sendfile 的局域网聊天与文件传输系统
 * 课程:   UNIX 程序设计 / 期末自选项目
 */
#ifndef LANTALK_H
#define LANTALK_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <time.h>
#include <ctype.h>
#include <limits.h>
#include <sys/types.h>

#define LT_VERSION          "1.0.0"
#define LT_DEFAULT_PORT     9527
#define LT_MAX_LINE         4096    /* 单行协议上限（含 \n） */
#define LT_MAX_NICK         32
#define LT_MAX_CLIENTS      1024    /* 全局在线连接上限 */
#define LT_MAX_WORKERS      16      /* prefork 进程池上限 */
#define LT_MAX_PATH         256
#define LT_MAX_BACKLOG      512
#define LT_FILE_CHUNK       (256 * 1024)

/* ---------------- 日志 ---------------- */
enum lt_loglevel {
    LT_LOG_ERROR = 0,
    LT_LOG_WARN  = 1,
    LT_LOG_INFO  = 2,
    LT_LOG_DEBUG = 3
};

void lt_log_init(const char *path, int level, int to_stderr);
void lt_log_set_level(int level);
void lt_log_close(void);
void lt_log(const char *file, int line, int level, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

#define log_error(...) lt_log(__FILE__, __LINE__, LT_LOG_ERROR, __VA_ARGS__)
#define log_warn(...)  lt_log(__FILE__, __LINE__, LT_LOG_WARN,  __VA_ARGS__)
#define log_info(...)  lt_log(__FILE__, __LINE__, LT_LOG_INFO,  __VA_ARGS__)
#define log_debug(...) lt_log(__FILE__, __LINE__, LT_LOG_DEBUG, __VA_ARGS__)

/* ---------------- 配置 ---------------- */
struct lt_config {
    int  port;
    char bind_addr[64];
    char share_dir[LT_MAX_PATH];
    char db_path[LT_MAX_PATH];
    char log_path[LT_MAX_PATH];
    int  min_workers;          /* 进程池下限 */
    int  max_workers;          /* 进程池上限 */
    int  threads_per_worker;   /* 每个 worker 的线程池大小 */
    int  scale_high;           /* 平均每 worker 超过多少连接就扩容 */
    int  scale_low;            /* 平均每 worker 低于多少连接就回收 */
    int  db_pool_size;         /* 每个 worker 的数据库连接池大小 */
    int  daemonize;
    int  delay_ms;             /* 模拟处理延迟（特性 12） */
    int  idle_timeout;         /* 无任何报文多少秒判定掉线 */
    int  heartbeat_interval;   /* 客户端心跳间隔（秒，仅用于提示） */
    int  verbose;
};

void lt_config_defaults(struct lt_config *cfg);

/* ---------------- 时间 ---------------- */
int64_t lt_now_ms(void);
void    lt_fmt_time(time_t t, char *buf, size_t buflen);   /* HH:MM:SS */

/* ---------------- 字符串 / 缓冲 ---------------- */
struct lt_buf {
    char  *data;
    size_t len;
    size_t cap;
};

void lt_buf_init(struct lt_buf *b);
void lt_buf_free(struct lt_buf *b);
void lt_buf_reset(struct lt_buf *b);
int  lt_buf_reserve(struct lt_buf *b, size_t need);
int  lt_buf_append(struct lt_buf *b, const void *data, size_t n);
int  lt_buf_appendf(struct lt_buf *b, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
/* 从 b 的头部取出一行（不含 \n），成功返回 1 并写入 out；不足一行返回 0 */
int  lt_buf_pop_line(struct lt_buf *b, char *out, size_t outcap);

size_t lt_strlcpy(char *dst, const char *src, size_t size);
char  *lt_trim(char *s);
int   lt_parse_int(const char *s, int *out);
int   lt_valid_nick(const char *nick);

/* 把 errno 变成可读串 */
const char *lt_errstr(int err);

#endif /* LANTALK_H */
