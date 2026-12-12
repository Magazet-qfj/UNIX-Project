/*
 * client.c - 客户端核心：连接、协议收发、聊天记录缓冲
 */
#include "client.h"

#include "net.h"
#include "proto.h"

#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>

#define CL_MAX_LINES 2000
#define CL_LINE_MAX  1024

/* ================= 显示缓冲 ================= */

void cl_addline(struct sc_client *cl, const char *fmt, ...)
{
    char buf[CL_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    char *copy = strdup(buf);
    if (copy == NULL)
        return;
    cl->seq++;

    if (cl->nlines < cl->caplines) {
        cl->lines[(cl->head + cl->nlines) % cl->caplines] = copy;
        cl->nlines++;
    } else {
        free(cl->lines[cl->head]);
        cl->lines[cl->head] = copy;
        cl->head = (cl->head + 1) % cl->caplines;
    }
}

const char *cl_line(struct sc_client *cl, int idx)
{
    if (idx < 0 || idx >= cl->nlines)
        return "";
    int pos = (cl->head + cl->nlines - 1 - idx) % cl->caplines;
    return cl->lines[pos];
}

int cl_line_count(struct sc_client *cl) { return cl->nlines; }

/* ================= 发送 ================= */

static int send_all(struct sc_client *cl, const char *data, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(cl->fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pfd = { .fd = cl->fd, .events = POLLOUT };
            if (poll(&pfd, 1, 2000) <= 0)
                return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

int cl_sendf(struct sc_client *cl, const char *fmt, ...)
{
    char buf[CL_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0)
        return -1;
    if ((size_t)n >= sizeof(buf))
        return -1;
    return send_all(cl, buf, (size_t)n);
}

/* ================= 协议处理 ================= */

static void finish_recv_file(struct sc_client *cl)
{
    if (cl->recv_fp != NULL) {
        fclose(cl->recv_fp);
        cl->recv_fp = NULL;
    }
    cl_addline(cl, "  << 文件接收完成：%s（%lld 字节）",
               cl->recv_name, cl->recv_size);
}

static void start_recv_file(struct sc_client *cl, const char *name, long long size)
{
    char path[SC_MAX_PATH * 2];
    snprintf(path, sizeof(path), "%s/%s", cl->file_dir, name);

    cl->recv_fp = fopen(path, "wb");
    if (cl->recv_fp == NULL) {
        cl_addline(cl, "  ! 无法写入文件 %s: %s（仍然接收并丢弃）",
                   path, strerror(errno));
    }
    cl->recv_remain = size;
    cl->recv_size   = size;
    sc_strlcpy(cl->recv_name, name, sizeof(cl->recv_name));
    cl_addline(cl, "  << 开始接收 %s（%lld 字节）", name, size);
    if (size == 0)
        finish_recv_file(cl);
}

static void handle_line(struct sc_client *cl, char *line)
{
    char ts[16];
    sc_fmt_time(time(NULL), ts, sizeof(ts));

    if (strncmp(line, "MSG ", 4) == 0) {
        char *p = line + 4;
        char *sp = strchr(p, ' ');
        if (sp == NULL)
            return;
        *sp = '\0';
        char *nick = p;
        char *text = sp + 1;

        /* 新协议是 MSG <seq> <nick> <text>；没有序号就当旧格式 */
        char *end = NULL;
        unsigned long long seq = strtoull(p, &end, 10);
        if (end == sp && seq > 0) {
            char *sp2 = strchr(text, ' ');
            if (sp2 == NULL)
                return;
            *sp2 = '\0';
            nick = text;
            text = sp2 + 1;
            if (seq <= cl->last_seq)
                return;          /* 重复或过期的消息，直接丢掉 */
            cl->last_seq = seq;
        }
        cl_addline(cl, "[%s] %s: %s", ts, nick, text);
    } else if (strncmp(line, "WELCOME ", 8) == 0) {
        cl->online = 1;
        sc_strlcpy(cl->nick, line + 8, sizeof(cl->nick));
        cl_addline(cl, "[%s] * %s 已登录", ts, cl->nick);
        cl_sendf(cl, "LIST\n");   /* 登录后自动拉一次在线列表 */
    } else if (strncmp(line, "SYS ", 4) == 0) {
        cl_addline(cl, "[%s] * %s", ts, line + 4);
    } else if (strncmp(line, "ERR ", 4) == 0) {
        cl_addline(cl, "[%s] ! %s", ts, line + 4);
    } else if (strncmp(line, "USR ", 4) == 0) {
        char *p = line + 4;
        char *sp = strchr(p, ' ');
        int count = 0;
        if (sp != NULL) {
            *sp = '\0';
            count = atoi(p);
            p = sp + 1;
        }
        cl->nusers = 0;
        char *tok = strtok(p, " ");
        while (tok != NULL && cl->nusers < 64) {
            sc_strlcpy(cl->users[cl->nusers], tok, SC_MAX_NICK);
            cl->nusers++;
            tok = strtok(NULL, " ");
        }
        char buf[512];
        size_t off = 0;
        off += (size_t)snprintf(buf + off, sizeof(buf) - off,
                                "[%s] * 在线 %d 人：", ts, count);
        for (int i = 0; i < cl->nusers && off < sizeof(buf) - 40; i++)
            off += (size_t)snprintf(buf + off, sizeof(buf) - off,
                                    "%s%s", i ? "、" : "", cl->users[i]);
        cl_addline(cl, "%s", buf);
    } else if (strncmp(line, "HIST ", 5) == 0) {
        char *p = line + 5;
        char *sp = strchr(p, ' ');
        if (sp == NULL)
            return;
        *sp = '\0';
        char *nick = p;
        char *text = sp + 1;

        /* 新格式 HIST <ts> <nick> <text>；没有时间戳就当旧格式 */
        char *end = NULL;
        long when = strtol(p, &end, 10);
        char hist_ts[16];
        sc_strlcpy(hist_ts, ts, sizeof(hist_ts));
        if (end == sp && when > 0) {
            char *sp2 = strchr(text, ' ');
            if (sp2 == NULL)
                return;
            *sp2 = '\0';
            nick = text;
            text = sp2 + 1;
            sc_fmt_time((time_t)when, hist_ts, sizeof(hist_ts));
        }
        cl_addline(cl, "[%s]   ~ %s: %s", hist_ts, nick, text);
    } else if (strcmp(line, "HISTEND") == 0) {
        cl_addline(cl, "[%s] * 历史消息结束", ts);
    } else if (strncmp(line, "FILE ", 5) == 0) {
        char name[128];
        long long size = 0;
        if (sscanf(line + 5, "%127s %lld", name, &size) == 2)
            start_recv_file(cl, name, size);
    } else if (strncmp(line, "PONG", 4) == 0) {
        long long seq = 0;
        if (sscanf(line + 4, "%lld", &seq) == 1 && seq > 0)
            cl->rtt_ms = sc_now_ms() - seq;
    } else if (strncmp(line, "PING ", 5) == 0) {
        cl_sendf(cl, "PONG %s\n", line + 5);
    }
}

/* ================= 主循环 ================= */

static void process_input(struct sc_client *cl)
{
    char line[CL_LINE_MAX];

    while (1) {
        if (cl->recv_remain > 0) {
            size_t take = cl->in.len;
            if ((long long)take > cl->recv_remain)
                take = (size_t)cl->recv_remain;
            if (take == 0)
                break;
            if (cl->recv_fp != NULL)
                fwrite(cl->in.data, 1, take, cl->recv_fp);
            memmove(cl->in.data, cl->in.data + take, cl->in.len - take);
            cl->in.len -= take;
            cl->recv_remain -= (long long)take;
            if (cl->recv_remain == 0)
                finish_recv_file(cl);
            continue;
        }
        if (!sc_buf_pop_line(&cl->in, line, sizeof(line)))
            break;
        handle_line(cl, line);
    }
}

int cl_pump(struct sc_client *cl, int timeout_ms)
{
    unsigned long before = cl->seq;

    struct pollfd pfd;
    pfd.fd      = cl->fd;
    pfd.events  = POLLIN;
    pfd.revents = 0;

    int rc = poll(&pfd, 1, timeout_ms);
    if (rc > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR))) {
        char buf[8192];
        for (;;) {
            ssize_t n = recv(cl->fd, buf, sizeof(buf), 0);
            if (n > 0) {
                sc_buf_append(&cl->in, buf, (size_t)n);
                continue;
            }
            if (n == 0) {
                cl->quit = 1;
                break;
            }
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            cl->quit = 1;
            break;
        }
        process_input(cl);
    } else if (rc < 0 && errno != EINTR) {
        cl->quit = 1;
    }

    if (cl->online) {
        int64_t now = sc_now_ms();
        if (now - cl->last_ping_ms >= 3000) {
            cl->last_ping_ms = now;
            cl_sendf(cl, "PING %lld\n", (long long)now);
        }
    }

    return (int)(cl->seq - before);
}

/* ================= 连接 ================= */

int cl_connect(struct sc_client *cl, const char *host, int port,
               const char *nick, char *err, size_t errlen)
{
    memset(cl, 0, sizeof(*cl));
    cl->fd = -1;
    cl->port = port;
    sc_strlcpy(cl->host, host, sizeof(cl->host));
    sc_strlcpy(cl->nick, nick, sizeof(cl->nick));
    sc_strlcpy(cl->file_dir, "./downloads", sizeof(cl->file_dir));

    cl->caplines = CL_MAX_LINES;
    cl->lines = calloc((size_t)cl->caplines, sizeof(char *));
    if (cl->lines == NULL) {
        snprintf(err, errlen, "内存不足");
        return -1;
    }
    sc_buf_init(&cl->in);

    cl->fd = sc_tcp_connect(host, port, 3000, err, errlen);
    if (cl->fd < 0)
        return -1;

    if (sc_set_nonblock(cl->fd) < 0) {
        snprintf(err, errlen, "设置非阻塞失败: %s", strerror(errno));
        close(cl->fd);
        cl->fd = -1;
        return -1;
    }

    if (cl_sendf(cl, "LOGIN %s\n", nick) < 0) {
        snprintf(err, errlen, "发送登录请求失败");
        close(cl->fd);
        cl->fd = -1;
        return -1;
    }
    cl->last_ping_ms = sc_now_ms();
    cl_addline(cl, " * 正在连接 %s:%d", host, port);
    return 0;
}

void cl_close(struct sc_client *cl)
{
    if (cl->fd >= 0) {
        close(cl->fd);
        cl->fd = -1;
    }
    if (cl->recv_fp != NULL) {
        fclose(cl->recv_fp);
        cl->recv_fp = NULL;
    }
    for (int i = 0; i < cl->nlines; i++) {
        int pos = (cl->head + i) % cl->caplines;
        free(cl->lines[pos]);
    }
    free(cl->lines);
    cl->lines = NULL;
    cl->nlines = 0;
    sc_buf_free(&cl->in);
}

/* ================= 入口 ================= */

static void usage_client(const char *prog)
{
    printf("用法: %s [选项]\n\n", prog);
    printf("  -H, --host ADDR   服务器地址（默认 127.0.0.1）\n");
    printf("  -p, --port N      端口（默认 %d）\n", SC_DEFAULT_PORT);
    printf("  -n, --nick NAME   昵称（不填则启动时提示输入）\n");
    printf("  -P, --plain       纯命令行模式（不启用 ncurses）\n");
    printf("  -d, --dir DIR     接收文件的目录（默认 ./downloads）\n");
    printf("  -h, --help        帮助\n");
}

int main(int argc, char **argv)
{
    const char *host = "127.0.0.1";
    int port = SC_DEFAULT_PORT;
    int plain = 0;
    int nick_given = 0;
    char nick[SC_MAX_NICK];
    char dir[SC_MAX_PATH];
    sc_strlcpy(dir, "./downloads", sizeof(dir));

    const char *user = getenv("USER");
    if (user == NULL || *user == '\0')
        user = getenv("LOGNAME");
    snprintf(nick, sizeof(nick), "%s", (user && *user) ? user : "guest");

    int opt;
    static struct option longopts[] = {
        {"host",  required_argument, NULL, 'H'},
        {"port",  required_argument, NULL, 'p'},
        {"nick",  required_argument, NULL, 'n'},
        {"plain", no_argument,       NULL, 'P'},
        {"dir",   required_argument, NULL, 'd'},
        {"help",  no_argument,       NULL, 'h'},
        {NULL, 0, NULL, 0}
    };

    while ((opt = getopt_long(argc, argv, "H:p:n:Pd:h", longopts, NULL)) != -1) {
        switch (opt) {
        case 'H': host = optarg; break;
        case 'p':
            if (sc_parse_int(optarg, &port) < 0 || port <= 0 || port > 65535) {
                fprintf(stderr, "端口非法\n");
                return 1;
            }
            break;
        case 'n':
            sc_strlcpy(nick, optarg, sizeof(nick));
            nick_given = 1;
            break;
        case 'P': plain = 1; break;
        case 'd': sc_strlcpy(dir, optarg, sizeof(dir)); break;
        case 'h': usage_client(argv[0]); return 0;
        default:  usage_client(argv[0]); return 1;
        }
    }

    if (!nick_given && isatty(STDIN_FILENO)) {
        char line[SC_MAX_NICK];
        printf("SimpleChat 客户端\n");
        printf("请输入昵称（直接回车用 %s）: ", nick);
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) != NULL) {
            char *p = sc_trim(line);
            if (*p != '\0')
                sc_strlcpy(nick, p, sizeof(nick));
        }
        printf("\n");
    }

    if (!sc_valid_nick(nick)) {
        fprintf(stderr, "昵称非法：%s\n", nick);
        return 1;
    }

    if (!isatty(STDIN_FILENO))
        plain = 1;

    struct sc_client cl;
    char err[256];
    if (cl_connect(&cl, host, port, nick, err, sizeof(err)) < 0) {
        fprintf(stderr, "连接 %s:%d 失败：%s\n", host, port, err);
        return 1;
    }
    sc_strlcpy(cl.file_dir, dir, sizeof(cl.file_dir));
    mkdir(cl.file_dir, 0755);

    signal(SIGPIPE, SIG_IGN);

    int rc;
#ifdef SC_NO_CURSES
    plain = 1;
    (void)plain;
    rc = ui_run_plain(&cl);
#else
    rc = plain ? ui_run_plain(&cl) : ui_run_curses(&cl);
#endif
    cl_close(&cl);
    return rc;
}
