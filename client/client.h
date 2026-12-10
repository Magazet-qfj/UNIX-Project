/*
 * client.h - 客户端核心：连接、协议解析、聊天记录
 */
#ifndef LANTALK_CLIENT_H
#define LANTALK_CLIENT_H

#include "lantalk.h"

struct lt_client {
    int      fd;
    char     host[64];
    int      port;
    char     nick[LT_MAX_NICK];
    int      online;
    int      quit;

    int64_t  last_ping_ms;
    int64_t  rtt_ms;
    uint64_t last_seq;   /* 已显示的最大消息序号 */

    struct lt_buf in;

    FILE    *recv_fp;
    char     recv_name[128];
    long long recv_remain;
    long long recv_size;

    char   **lines;
    int      nlines;
    int      caplines;
    int      head;          /* 环形缓冲里最旧一行的下标 */
    unsigned long seq;      /* 累计产生过多少行（用于前端增量绘制） */

    char     users[64][LT_MAX_NICK];
    int      nusers;

    char     file_dir[LT_MAX_PATH];
};

int  cl_connect(struct lt_client *cl, const char *host, int port,
                const char *nick, char *err, size_t errlen);
void cl_close(struct lt_client *cl);

/* 读 socket 并处理最多 timeout_ms 毫秒；返回新增的显示行数 */
int  cl_pump(struct lt_client *cl, int timeout_ms);
int  cl_sendf(struct lt_client *cl, const char *fmt, ...)
     __attribute__((format(printf, 2, 3)));

const char *cl_line(struct lt_client *cl, int idx);  /* 0 = 最新 */
int  cl_line_count(struct lt_client *cl);

void cl_addline(struct lt_client *cl, const char *fmt, ...)
     __attribute__((format(printf, 2, 3)));

/* 两个前端 */
int ui_run_plain(struct lt_client *cl);
int ui_run_curses(struct lt_client *cl);

#endif /* LANTALK_CLIENT_H */
