/*
 * worker.c - epoll 事件循环 worker
 *
 * 每个 worker 管住自己名下的连接：
 *   - epoll 边缘触发 + 非阻塞读写
 *   - 聊天广播：本进程直接发，跨进程走 SysV 队列
 *   - 写库、查历史、模拟延迟交给线程池
 *   - 文件下载用 sendfile，心跳超时断开
 */
#include "server.h"

#include "net.h"
#include "pool.h"
#include "proto.h"
#include "shared.h"
#include "store.h"

#include <pthread.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/sendfile.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>

#define CONN_FREE     0
#define CONN_ACTIVE   1
#define CONN_CLOSING  2

#define OUT_SOFT_LIMIT (1024 * 1024)   /* 慢客户端积压上限 */
#define IN_SOFT_LIMIT  (SC_MAX_LINE * 8)

struct sc_loop;

struct conn {
    struct sc_loop *lp;
    int       fd;
    int       slot;
    uint32_t  gen;
    int       state;
    int       logged_in;
    int       uid;
    int       want_close;
    int       watching_out;

    char      nick[SC_MAX_NICK];
    char      peer[64];
    time_t    last_active;

    struct sc_buf in;
    struct sc_buf out;

    int       file_fd;
    int       file_active;
    off_t     file_off;
    size_t    file_remain;

    uint64_t  bytes_in;
    uint64_t  bytes_out;
};

struct completion {
    struct completion *next;
    int          slot;
    uint32_t     gen;
    struct sc_buf data;
};

struct sc_loop {
    struct sc_config   cfg;
    struct sc_shared  *shm;
    int                idx;
    int                listen_fd;
    int                epfd;
    int                efd;          /* eventfd：线程池唤醒事件循环 */
    int                sfd;          /* signalfd：优雅退出 */
    struct sc_pool    *pool;
    struct sc_dbpool  *db;
    struct conn      **conns;        /* 按共享表 slot 索引 */
    uint32_t           next_gen;
    int                stopping;

    pthread_mutex_t    done_lock;
    struct completion *done_head;
    struct completion *done_tail;
};

/* ================= 小工具 ================= */

static void enable_out(struct conn *c)
{
    if (c->watching_out || c->fd < 0)
        return;
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events  = EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET;
    ev.data.ptr = c;
    if (epoll_ctl(c->lp->epfd, EPOLL_CTL_MOD, c->fd, &ev) == 0)
        c->watching_out = 1;
}

static void disable_out(struct conn *c)
{
    if (!c->watching_out || c->fd < 0)
        return;
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events  = EPOLLIN | EPOLLRDHUP | EPOLLET;
    ev.data.ptr = c;
    if (epoll_ctl(c->lp->epfd, EPOLL_CTL_MOD, c->fd, &ev) == 0)
        c->watching_out = 0;
}

static int conn_send(struct conn *c, const char *data, size_t len)
{
    if (c->state == CONN_FREE || c->fd < 0)
        return -1;
    if (c->out.len + len > OUT_SOFT_LIMIT)
        return -1;
    if (sc_buf_append(&c->out, data, len) < 0)
        return -1;
    enable_out(c);
    return 0;
}

static int conn_printf(struct conn *c, const char *fmt, ...)
{
    char line[SC_MAX_LINE];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0)
        return -1;
    if ((size_t)n >= sizeof(line))
        return -1;
    return conn_send(c, line, (size_t)n);
}

static void conn_destroy(struct conn *c);
static void send_userlist(struct conn *c);
static void broadcast_userlist(struct sc_loop *lp);

static void conn_maybe_finish(struct conn *c)
{
    if (c->want_close && c->out.len == 0 && !c->file_active)
        conn_destroy(c);
}

/* 把 out 缓冲区里的待发数据写出去 */
static int conn_flush(struct conn *c)
{
    while (c->out.len > 0 && c->fd >= 0) {
        ssize_t n = write(c->fd, c->out.data, c->out.len);
        if (n > 0) {
            c->out.len -= (size_t)n;
            memmove(c->out.data, c->out.data + n, c->out.len);
            c->bytes_out += (uint64_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        if (n < 0 && errno == EINTR)
            continue;
        return -1;
    }
    return 0;
}

/* out 空了之后，继续发挂起的文件 */
static int conn_sendfile(struct conn *c)
{
    while (c->file_active && c->fd >= 0 && c->out.len == 0) {
        size_t want = c->file_remain;
        if (want > SC_FILE_CHUNK)
            want = SC_FILE_CHUNK;

        ssize_t n = sendfile(c->fd, c->file_fd, &c->file_off, want);
        if (n > 0) {
            c->file_remain -= (size_t)n;
            c->bytes_out   += (uint64_t)n;
            if (c->file_remain == 0) {
                close(c->file_fd);
                c->file_fd     = -1;
                c->file_active = 0;
                break;
            }
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        if (n < 0 && errno == EINTR)
            continue;
        return -1;
    }
    return 0;
}

static void conn_destroy(struct conn *c)
{
    if (c == NULL || c->state == CONN_FREE)
        return;

    struct sc_loop *lp = c->lp;
    if (c->fd >= 0) {
        epoll_ctl(lp->epfd, EPOLL_CTL_DEL, c->fd, NULL);
        close(c->fd);
        c->fd = -1;
    }
    if (c->file_fd >= 0) {
        close(c->file_fd);
        c->file_fd = -1;
    }
    c->file_active = 0;
    sc_slot_free(lp->shm, c->slot);

    if (c->slot >= 0 && c->slot < SC_MAX_CLIENTS && lp->conns[c->slot] == c)
        lp->conns[c->slot] = NULL;

    broadcast_userlist(lp);

    c->state = CONN_FREE;
    sc_buf_free(&c->in);
    sc_buf_free(&c->out);
    free(c);
}

/* ================= 线程池任务 ================= */

enum {
    TASK_SAVE_MSG = 0,
    TASK_HISTORY  = 1
};

struct db_task {
    struct sc_loop *lp;
    int      kind;
    int      slot;
    uint32_t gen;
    int      uid;
    char     nick[SC_MAX_NICK];
    char     text[SC_MAX_MSG];
    int      with_end;   /* 历史查询是否补 HISTEND */
};

static void loop_post(struct sc_loop *lp, int slot, uint32_t gen,
                      struct sc_buf *data)
{
    struct completion *cp = calloc(1, sizeof(*cp));
    if (cp == NULL) {
        sc_buf_free(data);
        return;
    }
    cp->slot = slot;
    cp->gen  = gen;
    cp->data = *data;
    sc_buf_init(data);

    pthread_mutex_lock(&lp->done_lock);
    if (lp->done_tail == NULL)
        lp->done_head = cp;
    else
        lp->done_tail->next = cp;
    lp->done_tail = cp;
    pthread_mutex_unlock(&lp->done_lock);

    uint64_t one = 1;
    (void)!write(lp->efd, &one, sizeof(one));
}

static void db_task_run(void *arg)
{
    struct db_task *t = arg;
    struct sc_loop *lp = t->lp;

    if (t->kind == TASK_SAVE_MSG && lp->cfg.delay_ms > 0)
        usleep((useconds_t)lp->cfg.delay_ms * 1000);   /* 模拟慢操作 */

    struct sc_store_conn *c = sc_dbpool_acquire(lp->db, 3000);
    if (c == NULL) {
        log_warn("线程池任务：3 秒内没拿到数据库连接");
        free(t);
        return;
    }

    if (t->kind == TASK_SAVE_MSG) {
        if (sc_store_save_msg(c, t->uid, t->nick, t->text) < 0)
            log_warn("消息落库失败");
    } else if (t->kind == TASK_HISTORY) {
        struct sc_msg_row rows[SC_HIST_LIMIT];
        int n = sc_store_recent(c, SC_HIST_LIMIT, rows, SC_HIST_LIMIT);
        struct sc_buf b;
        sc_buf_init(&b);
        for (int i = 0; i < n; i++)
            sc_buf_appendf(&b, "HIST %ld %s %s\n",
                           (long)rows[i].ts, rows[i].nick, rows[i].text);
        if (t->with_end)
            sc_buf_appendf(&b, "HISTEND\n");
        loop_post(lp, t->slot, t->gen, &b);
    }
    sc_dbpool_release(lp->db, c);
    free(t);
}

static void submit_history(struct conn *c, int with_end)
{
    struct db_task *t = calloc(1, sizeof(*t));
    if (t == NULL)
        return;
    t->lp   = c->lp;
    t->kind = TASK_HISTORY;
    t->slot = c->slot;
    t->gen  = c->gen;
    t->uid  = c->uid;
    t->with_end = with_end;
    sc_strlcpy(t->nick, c->nick, sizeof(t->nick));
    if (sc_pool_submit(c->lp->pool, db_task_run, t) < 0)
        free(t);
}

static void submit_save(struct conn *c, const char *text)
{
    struct db_task *t = calloc(1, sizeof(*t));
    if (t == NULL)
        return;
    t->lp   = c->lp;
    t->kind = TASK_SAVE_MSG;
    t->slot = c->slot;
    t->gen  = c->gen;
    t->uid  = c->uid;
    sc_strlcpy(t->nick, c->nick, sizeof(t->nick));
    sc_strlcpy(t->text, text, sizeof(t->text));
    if (sc_pool_submit(c->lp->pool, db_task_run, t) < 0)
        free(t);
}

/* ================= 广播 ================= */

static void broadcast_local(struct sc_loop *lp, struct conn *from,
                            uint64_t seq, const char *nick, const char *text)
{
    for (int i = 0; i < SC_MAX_CLIENTS; i++) {
        struct conn *c = lp->conns[i];
        if (c == NULL || c == from || !c->logged_in)
            continue;
        if (conn_printf(c, "MSG %llu %s %s\n",
                        (unsigned long long)seq, nick, text) < 0)
            c->want_close = 1;
    }
}

static void broadcast_msg(struct sc_loop *lp, struct conn *from, const char *text)
{
    struct sc_shared *shm = lp->shm;
    uint64_t seq;

    /* 先取一个全局递增序号，保证所有客户端看到同样的顺序 */
    sc_shared_lock(shm);
    seq = ++shm->msg_seq;
    shm->total_msgs++;
    if (from->slot >= 0 && from->slot < SC_MAX_CLIENTS)
        shm->clients[from->slot].msgs_sent++;
    sc_shared_unlock(shm);

    broadcast_local(lp, from, seq, from->nick, text);

    /* 其它 worker：投递到它们各自的消息队列 */
    struct sc_bcast m;
    memset(&m, 0, sizeof(m));
    m.mtype = 1;
    m.seq = seq;
    m.origin_slot = from->slot;
    sc_strlcpy(m.nick, from->nick, sizeof(m.nick));
    sc_strlcpy(m.text, text, sizeof(m.text));

    int qids[SC_MAX_WORKERS];
    pid_t pids[SC_MAX_WORKERS];
    sc_shared_lock(shm);
    for (int i = 0; i < SC_MAX_WORKERS; i++) {
        qids[i] = shm->worker_mq[i];
        pids[i] = shm->worker_pid[i];
    }
    sc_shared_unlock(shm);

    for (int i = 0; i < SC_MAX_WORKERS; i++) {
        if (i == lp->idx || pids[i] <= 0 || qids[i] < 0)
            continue;

        int ok = 0;
        for (int tries = 0; tries < 3 && !ok; tries++) {
            if (sc_mq_send(qids[i], &m) == 0)
                ok = 1;
            else
                usleep(1000);
        }
        if (!ok) {
            sc_shared_lock(shm);
            shm->dropped_broadcast++;
            sc_shared_unlock(shm);
        }
    }
}

static void broadcast_userlist(struct sc_loop *lp)
{
    for (int i = 0; i < SC_MAX_CLIENTS; i++) {
        struct conn *c = lp->conns[i];
        if (c != NULL && c->logged_in)
            send_userlist(c);
    }

    struct sc_bcast m;
    memset(&m, 0, sizeof(m));
    m.mtype = 1;
    m.kind = 1;
    m.origin_slot = -1;

    struct sc_shared *shm = lp->shm;
    int qids[SC_MAX_WORKERS];
    pid_t pids[SC_MAX_WORKERS];
    sc_shared_lock(shm);
    for (int i = 0; i < SC_MAX_WORKERS; i++) {
        qids[i] = shm->worker_mq[i];
        pids[i] = shm->worker_pid[i];
    }
    sc_shared_unlock(shm);

    for (int i = 0; i < SC_MAX_WORKERS; i++) {
        if (i == lp->idx || pids[i] <= 0 || qids[i] < 0)
            continue;
        for (int tries = 0; tries < 3; tries++) {
            if (sc_mq_send(qids[i], &m) == 0)
                break;
            usleep(1000);
        }
    }
}

static void drain_mq(struct sc_loop *lp)
{
    struct sc_bcast m;
    int qid;
    sc_shared_lock(lp->shm);
    qid = lp->shm->worker_mq[lp->idx];
    sc_shared_unlock(lp->shm);

    while (sc_mq_recv(qid, &m) == 1) {
        if (m.kind == 1) {
            for (int i = 0; i < SC_MAX_CLIENTS; i++) {
                struct conn *c = lp->conns[i];
                if (c != NULL && c->logged_in)
                    send_userlist(c);
            }
            continue;
        }
        for (int i = 0; i < SC_MAX_CLIENTS; i++) {
            struct conn *c = lp->conns[i];
            if (c == NULL || !c->logged_in)
                continue;
            if (c->slot == m.origin_slot)
                continue;
            if (conn_printf(c, "MSG %llu %s %s\n",
                            (unsigned long long)m.seq, m.nick, m.text) < 0)
                c->want_close = 1;
        }
    }
}

/* ================= 协议处理 ================= */

static void do_login(struct conn *c, const char *arg)
{
    char nick[SC_MAX_NICK];
    sc_strlcpy(nick, arg, sizeof(nick));
    sc_trim(nick);

    if (c->logged_in) {
        conn_printf(c, "ERR 400 已经登录过了\n");
        return;
    }
    if (!sc_valid_nick(nick)) {
        conn_printf(c, "ERR 401 昵称非法（1~31 个可见字符，不能带空格）\n");
        return;
    }
    struct sc_store_conn *sc = sc_dbpool_acquire(c->lp->db, 2000);
    if (sc == NULL) {
        conn_printf(c, "ERR 503 数据库繁忙，请稍后再试\n");
        return;
    }
    int uid = 0;
    int rc = sc_store_login(sc, nick, &uid);
    sc_dbpool_release(c->lp->db, sc);
    if (rc < 0) {
        conn_printf(c, "ERR 500 登录失败\n");
        return;
    }

    /* 查重与占位在同一把共享锁里完成，避免两个 worker 同时放行同名用户 */
    if (sc_slot_claim(c->lp->shm, c->slot, nick, uid) < 0) {
        conn_printf(c, "ERR 409 昵称 %s 已在线\n", nick);
        return;
    }
    sc_strlcpy(c->nick, nick, sizeof(c->nick));
    c->uid   = uid;
    c->logged_in = 1;
    c->state = CONN_ACTIVE;

    conn_printf(c, "WELCOME %s\n", nick);
    submit_history(c, 0);   /* 晚进来的人也能看到最近的聊天 */
    broadcast_userlist(c->lp);
    log_info("用户上线 nick=%s slot=%d worker=%d uid=%d",
             nick, c->slot, c->lp->idx, uid);
}

static void send_userlist(struct conn *c)
{
    char nicks[64][SC_MAX_NICK];
    int count = 0;
    int n = sc_slot_nicks(c->lp->shm, &count, nicks, 64);

    struct sc_buf b;
    sc_buf_init(&b);
    sc_buf_appendf(&b, "USR %d", count);
    for (int i = 0; i < n; i++)
        sc_buf_appendf(&b, " %s", nicks[i]);
    sc_buf_append(&b, "\n", 1);
    conn_send(c, b.data ? b.data : "\n", b.len);
    sc_buf_free(&b);
}

static void do_list(struct conn *c)
{
    send_userlist(c);
}

static void do_file(struct conn *c, const char *arg)
{
    char name[128];
    sc_strlcpy(name, arg, sizeof(name));
    sc_trim(name);

    if (name[0] == '\0' || strchr(name, '/') != NULL ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        conn_printf(c, "ERR 403 非法文件名\n");
        return;
    }

    char path[SC_MAX_PATH * 2];
    snprintf(path, sizeof(path), "%s/%s", c->lp->cfg.share_dir, name);

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        conn_printf(c, "ERR 404 文件不存在: %s\n", name);
        return;
    }
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        close(fd);
        conn_printf(c, "ERR 404 不是普通文件: %s\n", name);
        return;
    }

    if (conn_printf(c, "FILE %s %lld\n", name, (long long)st.st_size) < 0) {
        close(fd);
        c->want_close = 1;
        return;
    }

    c->file_fd     = fd;
    c->file_off    = 0;
    c->file_remain = (size_t)st.st_size;
    c->file_active = 1;
    if (c->file_remain == 0) {
        close(c->file_fd);
        c->file_fd     = -1;
        c->file_active = 0;
    }
    enable_out(c);
    log_info("开始向 slot=%d 发送文件 %s（%lld 字节，sendfile）",
             c->slot, name, (long long)st.st_size);
}

static void handle_line(struct conn *c, char *line)
{
    while (*line == ' ')
        line++;

    if (strncmp(line, "LOGIN ", 6) == 0) {
        do_login(c, line + 6);
    } else if (strcmp(line, "LOGIN") == 0) {
        conn_printf(c, "ERR 401 用法: LOGIN <nick>\n");
    } else if (strncmp(line, "MSG ", 4) == 0) {
        if (!c->logged_in) {
            conn_printf(c, "ERR 400 请先 LOGIN\\n");
            return;
        }
        char *text = line + 4;
        if (strlen(text) >= SC_MAX_MSG) {
            conn_printf(c, "ERR 413 消息太长（上限 %d 字节）\n", SC_MAX_MSG - 1);
            return;
        }
        broadcast_msg(c->lp, c, text);
        submit_save(c, text);
    } else if (strcmp(line, "LIST") == 0) {
        do_list(c);
    } else if (strcmp(line, "HIST") == 0) {
        if (!c->logged_in) {
            conn_printf(c, "ERR 400 请先 LOGIN\\n");
            return;
        }
        submit_history(c, 1);
    } else if (strncmp(line, "FILE ", 5) == 0) {
        if (!c->logged_in) {
            conn_printf(c, "ERR 400 请先 LOGIN\\n");
            return;
        }
        do_file(c, line + 5);
    } else if (strncmp(line, "PING", 4) == 0) {
        const char *seq = line + 4;
        while (*seq == ' ')
            seq++;
        conn_printf(c, "PONG %s\n", seq);
    } else if (strcmp(line, "QUIT") == 0) {
        conn_printf(c, "SYS 再见\n");
        c->want_close = 1;
    } else if (line[0] != '\0') {
        conn_printf(c, "ERR 400 未知命令\n");
    }
}

/* ================= 连接事件 ================= */

static void conn_read(struct conn *c)
{
    char buf[8192];

    for (;;) {
        ssize_t n = read(c->fd, buf, sizeof(buf));
        if (n > 0) {
            if (c->in.len + (size_t)n > IN_SOFT_LIMIT) {
                c->want_close = 1;
                return;
            }
            if (sc_buf_append(&c->in, buf, (size_t)n) < 0) {
                c->want_close = 1;
                return;
            }
            c->bytes_in += (uint64_t)n;
            c->last_active = time(NULL);
            sc_slot_touch(c->lp->shm, c->slot);
            continue;
        }
        if (n == 0) {
            c->want_close = 1;
            return;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            break;
        if (errno == EINTR)
            continue;
        c->want_close = 1;
        return;
    }

    char line[SC_MAX_LINE];
    while (sc_buf_pop_line(&c->in, line, sizeof(line))) {
        handle_line(c, line);
        if (c->state == CONN_FREE || c->want_close)
            break;
    }

    /* 一行还没收全却已经超长：协议异常 */
    if (c->in.len > SC_MAX_LINE) {
        log_warn("slot=%d 单行超长，断开", c->slot);
        c->want_close = 1;
    }
}

static void conn_event(struct conn *c, uint32_t events)
{
    if (c->state == CONN_FREE)
        return;

    if (events & (EPOLLERR | EPOLLHUP)) {
        conn_destroy(c);
        return;
    }

    if (events & EPOLLIN)
        conn_read(c);
    if (c->state == CONN_FREE)
        return;

    if (events & EPOLLOUT) {
        if (conn_flush(c) < 0) {
            conn_destroy(c);
            return;
        }
        if (c->state == CONN_FREE)
            return;
        if (conn_sendfile(c) < 0) {
            conn_destroy(c);
            return;
        }
    }
    if (c->state == CONN_FREE)
        return;

    if (events & EPOLLRDHUP)
        c->want_close = 1;

    if (c->out.len == 0 && !c->file_active)
        disable_out(c);

    conn_maybe_finish(c);
}

/* ================= 完成队列 ================= */

static void drain_done(struct sc_loop *lp)
{
    pthread_mutex_lock(&lp->done_lock);
    struct completion *list = lp->done_head;
    lp->done_head = NULL;
    lp->done_tail = NULL;
    pthread_mutex_unlock(&lp->done_lock);

    while (list != NULL) {
        struct completion *cp = list;
        list = list->next;

        if (cp->slot >= 0 && cp->slot < SC_MAX_CLIENTS) {
            struct conn *c = lp->conns[cp->slot];
            if (c != NULL && c->gen == cp->gen && c->state == CONN_ACTIVE) {
                if (conn_send(c, cp->data.data, cp->data.len) < 0)
                    c->want_close = 1;
            }
        }
        sc_buf_free(&cp->data);
        free(cp);
    }
}

/* ================= 接受连接 ================= */

static void accept_all(struct sc_loop *lp)
{
    for (;;) {
        struct sockaddr_storage ss;
        socklen_t slen = sizeof(ss);
        int fd = accept4(lp->listen_fd, (struct sockaddr *)&ss, &slen,
                         SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            if (errno == EINTR)
                continue;
            if (errno == EMFILE || errno == ENFILE) {
                log_warn("文件描述符耗尽，暂停 accept");
                break;
            }
            log_warn("accept4: %s", strerror(errno));
            break;
        }
        sc_set_nodelay(fd);

        int slot = sc_slot_alloc(lp->shm, getpid(), lp->idx, fd);
        if (slot < 0) {
            const char *busy = "ERR 503 服务器已满\n";
            (void)!write(fd, busy, strlen(busy));
            close(fd);
            sc_shared_lock(lp->shm);
            lp->shm->rejected_clients++;
            sc_shared_unlock(lp->shm);
            continue;
        }

        struct conn *c = calloc(1, sizeof(*c));
        if (c == NULL) {
            sc_slot_free(lp->shm, slot);
            close(fd);
            continue;
        }

        c->lp      = lp;
        c->fd      = fd;
        c->slot    = slot;
        c->gen     = ++lp->next_gen;
        c->state   = CONN_ACTIVE;   /* 已连接，但还没 LOGIN */
        c->uid     = 0;
        c->file_fd = -1;
        c->last_active = time(NULL);
        sc_buf_init(&c->in);
        sc_buf_init(&c->out);
        sc_sock_ntop((struct sockaddr *)&ss, slen, c->peer, sizeof(c->peer));
        lp->conns[slot] = c;

        struct epoll_event ev;
        memset(&ev, 0, sizeof(ev));
        ev.events   = EPOLLIN | EPOLLRDHUP | EPOLLET;
        ev.data.ptr = c;
        if (epoll_ctl(lp->epfd, EPOLL_CTL_ADD, fd, &ev) < 0) {
            log_warn("epoll_ctl ADD: %s", strerror(errno));
            conn_destroy(c);
            continue;
        }

        conn_printf(c, "SYS 欢迎使用 SimpleChat %s\n",
                    SC_VERSION);
        log_debug("新连接 %s -> slot=%d", c->peer, slot);
    }
}

/* ================= 心跳 / 清理 ================= */

static void housekeeping(struct sc_loop *lp, time_t now)
{
    int timeout = lp->cfg.idle_timeout;
    if (timeout <= 0)
        timeout = 30;

    for (int i = 0; i < SC_MAX_CLIENTS; i++) {
        struct conn *c = lp->conns[i];
        if (c == NULL || c->state == CONN_FREE)
            continue;

        if (now - c->last_active > timeout) {
            log_info("slot=%d 心跳超时（%lds 无报文），断开",
                     c->slot, (long)(now - c->last_active));
            conn_printf(c, "SYS 心跳超时，连接关闭\n");
            c->want_close = 1;
            conn_flush(c);
            if (c->out.len == 0)
                conn_destroy(c);
        }
    }
}

/* ================= worker 主循环 ================= */

int sc_worker_main(struct sc_config *cfg, struct sc_shared *shm,
                   int widx, int listen_fd)
{
    struct sc_loop lp;
    memset(&lp, 0, sizeof(lp));
    lp.cfg       = *cfg;
    lp.shm       = shm;
    lp.idx       = widx;
    lp.listen_fd = listen_fd;
    lp.epfd      = -1;
    lp.efd       = -1;
    lp.sfd       = -1;
    lp.next_gen  = 0;

    signal(SIGPIPE, SIG_IGN);
    pthread_mutex_init(&lp.done_lock, NULL);

    lp.conns = calloc(SC_MAX_CLIENTS, sizeof(*lp.conns));
    if (lp.conns == NULL)
        return -1;

    lp.epfd = epoll_create1(EPOLL_CLOEXEC);
    if (lp.epfd < 0) {
        log_error("epoll_create1: %s", strerror(errno));
        goto fail;
    }
    lp.efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (lp.efd < 0) {
        log_error("eventfd: %s", strerror(errno));
        goto fail;
    }

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0)
        log_warn("sigprocmask: %s", strerror(errno));
    lp.sfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (lp.sfd < 0) {
        log_error("signalfd: %s", strerror(errno));
        goto fail;
    }

    lp.pool = sc_pool_create(cfg->threads_per_worker, 1024);
    if (lp.pool == NULL) {
        log_error("线程池创建失败");
        goto fail;
    }
    lp.db = sc_dbpool_create(cfg->db_path, cfg->db_pool_size);
    if (lp.db == NULL) {
        log_error("数据库连接池创建失败: %s", cfg->db_path);
        goto fail;
    }

    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
#ifdef EPOLLEXCLUSIVE
    ev.events   = EPOLLIN | EPOLLEXCLUSIVE;
#else
    /* 老内核/老 glibc 没有 EPOLLEXCLUSIVE，退化为普通水平触发 */
    ev.events   = EPOLLIN;
#endif
    ev.data.ptr = NULL;
    if (epoll_ctl(lp.epfd, EPOLL_CTL_ADD, listen_fd, &ev) < 0) {
        log_error("epoll_ctl ADD listen: %s", strerror(errno));
        goto fail;
    }

    memset(&ev, 0, sizeof(ev));
    ev.events   = EPOLLIN;
    ev.data.ptr = &lp.efd;
    if (epoll_ctl(lp.epfd, EPOLL_CTL_ADD, lp.efd, &ev) < 0) {
        log_error("epoll_ctl ADD eventfd: %s", strerror(errno));
        goto fail;
    }
    ev.events   = EPOLLIN;
    ev.data.ptr = &lp.sfd;
    if (epoll_ctl(lp.epfd, EPOLL_CTL_ADD, lp.sfd, &ev) < 0) {
        log_error("epoll_ctl ADD signalfd: %s", strerror(errno));
        goto fail;
    }

    log_info("worker#%d 启动 pid=%d，线程池 %d，连接池 %d",
             widx, (int)getpid(), cfg->threads_per_worker, cfg->db_pool_size);

    time_t last_tick = time(NULL);

    while (!lp.stopping) {
        struct epoll_event events[64];
        int n = epoll_wait(lp.epfd, events, 64, 50);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            log_error("epoll_wait: %s", strerror(errno));
            break;
        }

        for (int i = 0; i < n; i++) {
            struct conn *c = events[i].data.ptr;

            if (c == NULL) {
                accept_all(&lp);
            } else if (c == (struct conn *)&lp.efd) {
                uint64_t cnt;
                (void)!read(lp.efd, &cnt, sizeof(cnt));
                drain_done(&lp);
            } else if (c == (struct conn *)&lp.sfd) {
                struct signalfd_siginfo si;
                (void)!read(lp.sfd, &si, sizeof(si));
                log_info("worker#%d 收到信号 %u，准备退出",
                         widx, si.ssi_signo);
                lp.stopping = 1;
            } else {
                conn_event(c, events[i].events);
            }
        }

        drain_done(&lp);
        drain_mq(&lp);

        time_t now = time(NULL);
        if (now != last_tick) {
            last_tick = now;
            housekeeping(&lp, now);
        }
    }

    /* 收尾：先停线程池，再关连接 */
    if (lp.pool != NULL)
        sc_pool_destroy(lp.pool);
    for (int i = 0; i < SC_MAX_CLIENTS; i++) {
        if (lp.conns[i] != NULL)
            conn_destroy(lp.conns[i]);
    }
    if (lp.db != NULL)
        sc_dbpool_destroy(lp.db);

    close(lp.epfd);
    close(lp.efd);
    close(lp.sfd);
    free(lp.conns);
    pthread_mutex_destroy(&lp.done_lock);
    log_info("worker#%d 已退出", widx);
    return 0;

fail:
    if (lp.pool != NULL)
        sc_pool_destroy(lp.pool);
    if (lp.db != NULL)
        sc_dbpool_destroy(lp.db);
    if (lp.epfd >= 0)
        close(lp.epfd);
    if (lp.efd >= 0)
        close(lp.efd);
    if (lp.sfd >= 0)
        close(lp.sfd);
    free(lp.conns);
    pthread_mutex_destroy(&lp.done_lock);
    return -1;
}
