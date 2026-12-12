/*
 * sync_server.c - 同步阻塞版服务器，每连接一个线程
 *
 * accept/read/write 全是阻塞调用，用来和 epoll 版做对比。
 * 启动：simplechat-server -S -p 9528
 */
#include "server.h"

#include "net.h"
#include "proto.h"

#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>

#define SYNC_MAX_CLIENTS 128

struct sclient {
    int  used;
    int  fd;
    int  online;
    char nick[SC_MAX_NICK];
    pthread_mutex_t wlock;
};

static struct sclient  g_clients[SYNC_MAX_CLIENTS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned long long g_seq;
static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int sclient_printf(struct sclient *c, const char *fmt, ...)
{
    char line[SC_MAX_LINE];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0 || (size_t)n >= sizeof(line))
        return -1;

    pthread_mutex_lock(&c->wlock);
    ssize_t w = sc_write_full(c->fd, line, (size_t)n);
    pthread_mutex_unlock(&c->wlock);
    return (w == n) ? 0 : -1;
}

static void broadcast(struct sclient *from, const char *text)
{
    pthread_mutex_lock(&g_lock);
    unsigned long long seq = ++g_seq;
    for (int i = 0; i < SYNC_MAX_CLIENTS; i++) {
        struct sclient *c = &g_clients[i];
        if (!c->used || !c->online || c == from)
            continue;
        sclient_printf(c, "MSG %llu %s %s\n", seq, from->nick, text);
    }
    pthread_mutex_unlock(&g_lock);
}

static void *client_thread(void *arg)
{
    struct sclient *c = arg;
    char line[SC_MAX_LINE];

    sclient_printf(c, "SYS SimpleChat 同步版 %s，请用 LOGIN <nick> 登录\n",
                   SC_VERSION);

    while (!g_stop) {
        ssize_t n = sc_read_line(c->fd, line, sizeof(line));
        if (n <= 0)
            break;

        if (strncmp(line, "LOGIN ", 6) == 0) {
            char nick[SC_MAX_NICK];
            sc_strlcpy(nick, line + 6, sizeof(nick));
            sc_trim(nick);
            if (!sc_valid_nick(nick)) {
                sclient_printf(c, "ERR 401 昵称非法\n");
                continue;
            }
            pthread_mutex_lock(&g_lock);
            sc_strlcpy(c->nick, nick, sizeof(c->nick));
            c->online = 1;
            pthread_mutex_unlock(&g_lock);
            sclient_printf(c, "WELCOME %s\n", nick);
        } else if (strncmp(line, "MSG ", 4) == 0) {
            if (!c->online) {
                sclient_printf(c, "ERR 400 请先 LOGIN\n");
                continue;
            }
            broadcast(c, line + 4);
        } else if (strncmp(line, "PING", 4) == 0) {
            const char *seq = line + 4;
            while (*seq == ' ')
                seq++;
            sclient_printf(c, "PONG %s\n", seq);
        } else if (strcmp(line, "QUIT") == 0) {
            break;
        } else {
            sclient_printf(c, "ERR 400 未知命令\n");
        }
    }

    pthread_mutex_lock(&g_lock);
    c->used   = 0;
    c->online = 0;
    pthread_mutex_unlock(&g_lock);

    shutdown(c->fd, SHUT_RDWR);
    close(c->fd);
    pthread_mutex_destroy(&c->wlock);
    log_info("同步版客户端 %s 断开", c->nick);
    return NULL;
}

int sc_sync_server_run(struct sc_config *cfg)
{
    char err[256];
    int lfd = sc_tcp_listen(cfg->bind_addr, cfg->port, 64, 0, err, sizeof(err));
    if (lfd < 0) {
        log_error("同步版监听失败: %s", err);
        return -1;
    }
    if (sc_set_nonblock(lfd) == 0) {
        /* 恢复阻塞，本模式就是要演示“同步” */
        int flags = fcntl(lfd, F_GETFL, 0);
        if (flags >= 0)
            fcntl(lfd, F_SETFL, flags & ~O_NONBLOCK);
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    log_info("同步版服务器启动：%s:%d（每连接一个线程）",
             cfg->bind_addr, cfg->port);

    while (!g_stop) {
        struct sockaddr_storage ss;
        socklen_t slen = sizeof(ss);
        int fd = accept(lfd, (struct sockaddr *)&ss, &slen);
        if (fd < 0) {
            if (errno == EINTR)
                continue;
            log_warn("accept: %s", strerror(errno));
            break;
        }
        sc_set_nodelay(fd);

        pthread_mutex_lock(&g_lock);
        int slot = -1;
        for (int i = 0; i < SYNC_MAX_CLIENTS; i++) {
            if (!g_clients[i].used) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            pthread_mutex_unlock(&g_lock);
            const char *busy = "ERR 503 服务器已满\n";
            (void)!sc_write_full(fd, busy, strlen(busy));
            close(fd);
            continue;
        }
        struct sclient *c = &g_clients[slot];
        memset(c, 0, sizeof(*c));
        c->used = 1;
        c->fd   = fd;
        pthread_mutex_init(&c->wlock, NULL);
        pthread_mutex_unlock(&g_lock);

        pthread_t tid;
        if (pthread_create(&tid, NULL, client_thread, c) != 0) {
            pthread_mutex_lock(&g_lock);
            c->used = 0;
            pthread_mutex_unlock(&g_lock);
            close(fd);
            continue;
        }
        pthread_detach(tid);
        log_info("同步版接受连接，线程处理中（slot=%d）", slot);
    }

    close(lfd);
    log_info("同步版服务器退出");
    return 0;
}
