/*
 * sparrow.h - Sparrow 公共定义：配置、日志、时间与字符串工具
 *
 * Sparrow: 多进程 + 多线程 + epoll + sendfile 的局域网聊天与文件传输系统
 * 课程:   UNIX 程序设计 / 期末自选项目
 */
#ifndef SPARROW_H
#define SPARROW_H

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

#define SP_VERSION          "1.0.0"
#define SP_DEFAULT_PORT     9527
#define SP_MAX_LINE         4096    /* 单行协议上限（含 \n） */
#define SP_MAX_NICK         32
#define SP_MAX_CLIENTS      1024    /* 全局在线连接上限 */
#define SP_MAX_WORKERS      16      /* prefork 进程池上限 */
#define SP_MAX_PATH         256
#define SP_MAX_BACKLOG      512
#define SP_FILE_CHUNK       (256 * 1024)

/* ---------------- 日志 ---------------- */
enum sp_loglevel {
    SP_LOG_ERROR = 0,
    SP_LOG_WARN  = 1,
    SP_LOG_INFO  = 2,
    SP_LOG_DEBUG = 3
};

void sp_log_init(const char *path, int level, int to_stderr);
void sp_log_set_level(int level);
void sp_log_close(void);
void sp_log(const char *file, int line, int level, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

#define log_error(...) sp_log(__FILE__, __LINE__, SP_LOG_ERROR, __VA_ARGS__)
#define log_warn(...)  sp_log(__FILE__, __LINE__, SP_LOG_WARN,  __VA_ARGS__)
#define log_info(...)  sp_log(__FILE__, __LINE__, SP_LOG_INFO,  __VA_ARGS__)
#define log_debug(...) sp_log(__FILE__, __LINE__, SP_LOG_DEBUG, __VA_ARGS__)

/* ---------------- 配置 ---------------- */
struct sp_config {
    int  port;
    char bind_addr[64];
    char share_dir[SP_MAX_PATH];
    char db_path[SP_MAX_PATH];
    char log_path[SP_MAX_PATH];
    int  min_workers;          /* 进程池下限 */
    int  max_workers;          /* 进程池上限 */
    int  threads_per_worker;   /* 每个 worker 的线程池大小 */
    int  scale_high;           /* 平均每 worker 超过多少连接就扩容 */
    int  scale_low;            /* 平均每 worker 低于多少连接就回收 */
    int  db_pool_size;         /* 每个 worker 的数据库连接池大小 */
    int  daemonize;
    int  delay_ms;             /* 模拟处理延迟 */
    int  idle_timeout;         /* 无任何报文多少秒判定掉线 */
    int  heartbeat_interval;   /* 客户端心跳间隔（秒，仅用于提示） */
    int  verbose;
};

void sp_config_defaults(struct sp_config *cfg);

/* ---------------- 时间 ---------------- */
int64_t sp_now_ms(void);
void    sp_fmt_time(time_t t, char *buf, size_t buflen);   /* HH:MM:SS */

/* ---------------- 字符串 / 缓冲 ---------------- */
struct sp_buf {
    char  *data;
    size_t len;
    size_t cap;
};

void sp_buf_init(struct sp_buf *b);
void sp_buf_free(struct sp_buf *b);
void sp_buf_reset(struct sp_buf *b);
int  sp_buf_reserve(struct sp_buf *b, size_t need);
int  sp_buf_append(struct sp_buf *b, const void *data, size_t n);
int  sp_buf_appendf(struct sp_buf *b, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
/* 从 b 的头部取出一行（不含 \n），成功返回 1 并写入 out；不足一行返回 0 */
int  sp_buf_pop_line(struct sp_buf *b, char *out, size_t outcap);

size_t sp_strlcpy(char *dst, const char *src, size_t size);
char  *sp_trim(char *s);
int   sp_parse_int(const char *s, int *out);
int   sp_valid_nick(const char *nick);

/* 把 errno 变成可读串 */
const char *sp_errstr(int err);

#endif /* SPARROW_H */
