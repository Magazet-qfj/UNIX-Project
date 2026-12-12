/*
 * master.c - prefork 主进程
 *
 * master 不碰业务，只做三件事：
 *   - 建监听 socket，fork 出 N 个 worker 共享它
 *   - 回收退出的 worker，非预期退出就补一个
 *   - 按在线人数在 [min, max] 之间扩缩容
 */
#include "server.h"

#include "net.h"
#include "shared.h"

#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <time.h>

struct sc_master {
    struct sc_config  cfg;
    struct sc_shared *shm;
    int               listen_fd;
    int               retiring[SC_MAX_WORKERS];
};

/* ---------- 路径处理 ---------- */

static void make_abs(char *path, size_t cap)
{
    if (path[0] == '\0' || path[0] == '/')
        return;

    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) == NULL)
        return;

    char joined[PATH_MAX * 2];
    snprintf(joined, sizeof(joined), "%s/%s", cwd, path);

    char resolved[PATH_MAX];
    if (realpath(joined, resolved) != NULL) {
        sc_strlcpy(path, resolved, cap);
        return;
    }

    /* 文件还不存在：把目录部分解析掉，拼回文件名 */
    char *slash = strrchr(joined, '/');
    if (slash == NULL) {
        sc_strlcpy(path, joined, cap);
        return;
    }
    *slash = '\0';
    const char *base = slash + 1;
    if (realpath(joined, resolved) != NULL) {
        /* 不用 snprintf：源路径可能接近 PATH_MAX，目标只有 256，编译器会报截断 */
        sc_strlcpy(path, resolved, cap);
        size_t len = strlen(path);
        if (len + 1 < cap) {
            path[len] = '/';
            path[len + 1] = '\0';
            sc_strlcpy(path + len + 1, base, cap - len - 1);
        }
    } else {
        sc_strlcpy(path, joined, cap);
    }
}

/* ---------- 子进程管理 ---------- */

static int spawn_worker(struct sc_master *m)
{
    int idx = -1;
    for (int i = 0; i < SC_MAX_WORKERS; i++) {
        if (m->shm->worker_pid[i] == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        log_warn("进程池已满，无法再启动 worker");
        return -1;
    }

    /* 先给这个 worker 建一条专用广播队列，fork 后子进程直接继承 */
    int qid = sc_mq_create();
    if (qid < 0)
        log_warn("worker#%d 没有可用的消息队列，跨进程广播将降级", idx);
    m->shm->worker_mq[idx] = qid;

    pid_t pid = fork();
    if (pid < 0) {
        log_error("fork worker 失败: %s", strerror(errno));
        m->shm->worker_mq[idx] = -1;
        sc_mq_remove(qid);
        return -1;
    }
    if (pid == 0) {
        /* 子进程：进入事件循环，正常/异常退出都用 _exit 避免刷父进程缓冲 */
        int rc = sc_worker_main(&m->cfg, m->shm, idx, m->listen_fd);
        _exit(rc == 0 ? 0 : 1);
    }

    m->retiring[idx] = 0;
    sc_shared_lock(m->shm);
    m->shm->worker_pid[idx] = pid;
    int count = 0;
    for (int i = 0; i < SC_MAX_WORKERS; i++)
        if (m->shm->worker_pid[i] > 0)
            count++;
    m->shm->worker_count = count;
    sc_shared_unlock(m->shm);

    log_info("启动 worker#%d pid=%d（当前 %d 个）", idx, (int)pid, count);
    return idx;
}

static int current_workers(struct sc_master *m)
{
    int n = 0;
    for (int i = 0; i < SC_MAX_WORKERS; i++)
        if (m->shm->worker_pid[i] > 0)
            n++;
    return n;
}

static void reap_children(struct sc_master *m, int *running)
{
    for (;;) {
        int status = 0;
        pid_t pid = waitpid(-1, &status, WNOHANG);
        if (pid <= 0)
            break;

        int idx = -1;
        for (int i = 0; i < SC_MAX_WORKERS; i++) {
            if (m->shm->worker_pid[i] == pid) {
                idx = i;
                break;
            }
        }
        if (idx < 0)
            continue;

        int was_retiring = m->retiring[idx];
        sc_shared_lock(m->shm);
        m->shm->worker_pid[idx] = 0;
        int qid = m->shm->worker_mq[idx];
        m->shm->worker_mq[idx] = -1;
        int count = 0;
        for (int i = 0; i < SC_MAX_WORKERS; i++)
            if (m->shm->worker_pid[i] > 0)
                count++;
        m->shm->worker_count = count;
        sc_shared_unlock(m->shm);
        m->retiring[idx] = 0;
        if (qid >= 0)
            sc_mq_remove(qid);

        if (WIFSIGNALED(status))
            log_warn("worker#%d pid=%d 被信号 %d 终止",
                     idx, (int)pid, WTERMSIG(status));
        else
            log_info("worker#%d pid=%d 退出，状态码 %d",
                     idx, (int)pid, WEXITSTATUS(status));

        if (!m->shm->shutdown && !was_retiring) {
            log_warn("worker 非预期退出，立刻补一个");
            spawn_worker(m);
        }
    }
    *running = current_workers(m);
}

static void scale_workers(struct sc_master *m, int running)
{
    if (m->shm->shutdown)
        return;

    int active = m->shm->active_clients;
    int maxw   = m->cfg.max_workers;
    int minw   = m->cfg.min_workers;

    if (running < minw) {
        spawn_worker(m);
        return;
    }
    if (running >= maxw)
        return;

    /* 平均每 worker 超过 scale_high 就扩容，低于 scale_low 就缩容 */
    if (active > running * m->cfg.scale_high) {
        log_info("在线 %d 人 / %d 个 worker，扩容", active, running);
        spawn_worker(m);
        return;
    }
    if (running > minw && active < (running - 1) * m->cfg.scale_low) {
        int pick = -1;
        int fewest = INT_MAX;
        sc_shared_lock(m->shm);
        for (int i = 0; i < SC_MAX_WORKERS; i++) {
            if (m->shm->worker_pid[i] > 0 &&
                m->shm->worker_conns[i] < fewest) {
                fewest = m->shm->worker_conns[i];
                pick = i;
            }
        }
        pid_t pid = (pick >= 0) ? m->shm->worker_pid[pick] : 0;
        sc_shared_unlock(m->shm);

        if (pick >= 0 && pid > 0) {
            log_info("在线 %d 人 / %d 个 worker，回收 worker#%d（%d 个连接）",
                     active, running, pick, fewest);
            m->retiring[pick] = 1;
            kill(pid, SIGTERM);
        }
    }
}

static void shutdown_all(struct sc_master *m)
{
    log_info("开始关闭：通知 %d 个 worker 退出", current_workers(m));

    sc_shared_lock(m->shm);
    m->shm->shutdown = 1;
    pid_t pids[SC_MAX_WORKERS];
    for (int i = 0; i < SC_MAX_WORKERS; i++)
        pids[i] = m->shm->worker_pid[i];
    sc_shared_unlock(m->shm);

    for (int i = 0; i < SC_MAX_WORKERS; i++)
        if (pids[i] > 0)
            kill(pids[i], SIGTERM);

    int waited = 0;
    while (current_workers(m) > 0 && waited < 5000) {
        int running = 0;
        reap_children(m, &running);
        usleep(100 * 1000);
        waited += 100;
    }

    for (int i = 0; i < SC_MAX_WORKERS; i++) {
        pid_t pid = m->shm->worker_pid[i];
        if (pid > 0) {
            log_warn("worker#%d 未按时退出，强制 SIGKILL", i);
            kill(pid, SIGKILL);
            waitpid(pid, NULL, 0);
            m->shm->worker_pid[i] = 0;
        }
    }
}

/* ---------- 主入口 ---------- */

int sc_master_run(struct sc_config *cfg)
{
    struct sc_master m;
    memset(&m, 0, sizeof(m));
    m.cfg       = *cfg;
    m.listen_fd = -1;
    m.shm       = NULL;

    /* 校验配置 */
    if (m.cfg.min_workers < 1)
        m.cfg.min_workers = 1;
    if (m.cfg.max_workers < m.cfg.min_workers)
        m.cfg.max_workers = m.cfg.min_workers;
    if (m.cfg.max_workers > SC_MAX_WORKERS)
        m.cfg.max_workers = SC_MAX_WORKERS;
    if (m.cfg.threads_per_worker < 1)
        m.cfg.threads_per_worker = 1;
    if (m.cfg.db_pool_size < 1)
        m.cfg.db_pool_size = 1;

    make_abs(m.cfg.share_dir, sizeof(m.cfg.share_dir));
    make_abs(m.cfg.db_path, sizeof(m.cfg.db_path));
    if (m.cfg.log_path[0] != '\0')
        make_abs(m.cfg.log_path, sizeof(m.cfg.log_path));

    /* 阻断信号，统一用 sigtimedwait 处理，避免异步信号里做危险操作 */
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGHUP);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0)
        log_warn("sigprocmask: %s", strerror(errno));

    /* 守护进程化必须在创建任何线程/共享内存之前完成 */
    if (m.cfg.daemonize) {
        pid_t pid = fork();
        if (pid < 0) {
            log_error("daemon fork 失败: %s", strerror(errno));
            return -1;
        }
        if (pid > 0)
            _exit(0);

        if (setsid() < 0)
            log_warn("setsid: %s", strerror(errno));

        pid = fork();
        if (pid < 0)
            _exit(1);
        if (pid > 0)
            _exit(0);        /* 第二次 fork：不再是会话首进程 */

        if (chdir("/") < 0)
            log_warn("chdir(/): %s", strerror(errno));
        umask(0);

        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO)
                close(devnull);
        }

        if (m.cfg.log_path[0] == '\0')
            sc_strlcpy(m.cfg.log_path, "/tmp/simplechat.log",
                       sizeof(m.cfg.log_path));
    }

    if (m.cfg.log_path[0] != '\0')
        sc_log_init(m.cfg.log_path, m.cfg.verbose ? SC_LOG_DEBUG : SC_LOG_INFO,
                    m.cfg.daemonize ? 0 : 1);

    char err[256];
    m.listen_fd = sc_tcp_listen(m.cfg.bind_addr, m.cfg.port, SC_MAX_BACKLOG,
                                m.cfg.max_workers > 1, err, sizeof(err));
    if (m.listen_fd < 0) {
        log_error("监听失败: %s", err);
        return -1;
    }

    m.shm = sc_shared_create();
    if (m.shm == NULL)
        return -1;

    /* 队列按需创建：worker 启动时才建，退出时删，ipcs -q 里一行对应一个 worker */
    for (int i = 0; i < SC_MAX_WORKERS; i++) {
        m.shm->worker_mq[i] = -1;
        m.shm->worker_pid[i] = 0;
        m.shm->worker_conns[i] = 0;
    }

    log_info("SimpleChat %s 启动：监听 %s:%d，worker %d~%d，线程池 %d/进程，"
             "连接池 %d/进程，共享目录 %s",
             SC_VERSION, m.cfg.bind_addr, m.cfg.port,
             m.cfg.min_workers, m.cfg.max_workers,
             m.cfg.threads_per_worker, m.cfg.db_pool_size,
             m.cfg.share_dir);

    for (int i = 0; i < m.cfg.min_workers; i++)
        spawn_worker(&m);

    struct timespec tick;
    tick.tv_sec  = 0;
    tick.tv_nsec = 500 * 1000 * 1000;   /* 500ms */

    time_t last_scale = time(NULL);
    time_t last_stat  = time(NULL);
    int    running    = current_workers(&m);

    for (;;) {
        siginfo_t si;
        int sig = sigtimedwait(&mask, &si, &tick);

        if (sig == SIGTERM || sig == SIGINT) {
            log_info("收到退出信号 %d", sig);
            break;
        }
        if (sig == SIGHUP) {
            log_info("收到 SIGHUP，忽略（保持进程池不变）");
        }

        reap_children(&m, &running);

        time_t now = time(NULL);
        if (now - last_scale >= 3) {
            last_scale = now;
            scale_workers(&m, running);
            running = current_workers(&m);
        }
        if (now - last_stat >= 15) {
            last_stat = now;
            sc_shared_lock(m.shm);
            uint64_t msgs = m.shm->total_msgs;
            uint64_t bytes = m.shm->total_bytes;
            uint64_t dropped = m.shm->dropped_broadcast;
            int active = m.shm->active_clients;
            sc_shared_unlock(m.shm);
            log_info("状态：在线 %d，worker %d，消息 %llu，sendfile %llu 字节，"
                     "丢弃广播 %llu",
                     active, running,
                     (unsigned long long)msgs,
                     (unsigned long long)bytes,
                     (unsigned long long)dropped);
        }
    }

    shutdown_all(&m);

    for (int i = 0; i < SC_MAX_WORKERS; i++)
        sc_mq_remove(m.shm->worker_mq[i]);
    sc_shared_destroy(m.shm);
    close(m.listen_fd);

    log_info("SimpleChat 已退出");
    sc_log_close();
    return 0;
}
