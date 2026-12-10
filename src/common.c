/*
 * common.c - 配置、日志、时间、缓冲区与字符串工具
 */
#include "lantalk.h"

#include <sys/stat.h>
#include <sys/time.h>
#include <fcntl.h>
#include <pthread.h>

/* ================= 配置 ================= */

void lt_config_defaults(struct lt_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->port               = LT_DEFAULT_PORT;
    lt_strlcpy(cfg->bind_addr, "0.0.0.0", sizeof(cfg->bind_addr));
    lt_strlcpy(cfg->share_dir, "./share", sizeof(cfg->share_dir));
    lt_strlcpy(cfg->db_path, "./lantalk.db", sizeof(cfg->db_path));
    cfg->log_path[0]        = '\0';
    cfg->min_workers        = 2;
    cfg->max_workers        = 8;
    cfg->threads_per_worker = 4;
    cfg->scale_high         = 40;
    cfg->scale_low          = 8;
    cfg->db_pool_size       = 4;
    cfg->daemonize          = 0;
    cfg->delay_ms           = 0;
    cfg->idle_timeout       = 30;
    cfg->heartbeat_interval = 3;
    cfg->verbose            = 0;
}

/* ================= 日志 ================= */

static int  g_log_fd    = -1;
static int  g_log_level = LT_LOG_INFO;
static int  g_log_stderr = 1;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

void lt_log_init(const char *path, int level, int to_stderr)
{
    g_log_level  = level;
    g_log_stderr = to_stderr;
    if (path != NULL && path[0] != '\0') {
        int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (fd < 0) {
            fprintf(stderr, "[lantalk] 无法打开日志文件 %s: %s\n",
                    path, strerror(errno));
            return;
        }
        g_log_fd = fd;
    }
}

void lt_log_set_level(int level) { g_log_level = level; }

void lt_log_close(void)
{
    if (g_log_fd >= 0) {
        close(g_log_fd);
        g_log_fd = -1;
    }
}

static const char *level_name(int level)
{
    switch (level) {
    case LT_LOG_ERROR: return "ERROR";
    case LT_LOG_WARN:  return "WARN ";
    case LT_LOG_INFO:  return "INFO ";
    default:           return "DEBUG";
    }
}

void lt_log(const char *file, int line, int level, const char *fmt, ...)
{
    if (level > g_log_level)
        return;

    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    char ts[32];
    lt_fmt_time(time(NULL), ts, sizeof(ts));

    const char *base = strrchr(file, '/');
    base = (base != NULL) ? base + 1 : file;

    char out[1200];
    int n = snprintf(out, sizeof(out), "%s [%s] [%d] %s:%d %s\n",
                     ts, level_name(level), (int)getpid(), base, line, msg);
    if (n < 0)
        return;
    if ((size_t)n > sizeof(out))
        n = (int)sizeof(out);

    pthread_mutex_lock(&g_log_lock);
    if (g_log_fd >= 0)
        (void)!write(g_log_fd, out, (size_t)n);
    if (g_log_stderr)
        (void)!write(STDERR_FILENO, out, (size_t)n);
    pthread_mutex_unlock(&g_log_lock);
}

/* ================= 时间 ================= */

int64_t lt_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void lt_fmt_time(time_t t, char *buf, size_t buflen)
{
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, buflen, "%H:%M:%S", &tm);
}

/* ================= 缓冲区 ================= */

void lt_buf_init(struct lt_buf *b)
{
    b->data = NULL;
    b->len  = 0;
    b->cap  = 0;
}

void lt_buf_free(struct lt_buf *b)
{
    free(b->data);
    lt_buf_init(b);
}

void lt_buf_reset(struct lt_buf *b) { b->len = 0; }

int lt_buf_reserve(struct lt_buf *b, size_t need)
{
    if (b->len + need + 1 <= b->cap)
        return 0;

    size_t cap = (b->cap == 0) ? 256 : b->cap;
    while (cap < b->len + need + 1)
        cap *= 2;

    char *p = realloc(b->data, cap);
    if (p == NULL)
        return -1;
    b->data = p;
    b->cap  = cap;
    return 0;
}

int lt_buf_append(struct lt_buf *b, const void *data, size_t n)
{
    if (n == 0)
        return 0;
    if (lt_buf_reserve(b, n) < 0)
        return -1;
    memcpy(b->data + b->len, data, n);
    b->len += n;
    b->data[b->len] = '\0';
    return 0;
}

int lt_buf_appendf(struct lt_buf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        return -1;
    }
    if (lt_buf_reserve(b, (size_t)n) < 0) {
        va_end(ap2);
        return -1;
    }
    vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
    return 0;
}

int lt_buf_pop_line(struct lt_buf *b, char *out, size_t outcap)
{
    if (b->len == 0 || b->data == NULL)
        return 0;

    char *nl = memchr(b->data, '\n', b->len);
    if (nl == NULL)
        return 0;

    size_t linelen = (size_t)(nl - b->data);
    size_t copy    = linelen;
    if (copy > 0 && b->data[copy - 1] == '\r')
        copy--;
    if (copy >= outcap)
        copy = outcap - 1;
    memcpy(out, b->data, copy);
    out[copy] = '\0';

    size_t consume = linelen + 1;
    memmove(b->data, b->data + consume, b->len - consume);
    b->len -= consume;
    b->data[b->len] = '\0';
    return 1;
}

/* ================= 字符串 ================= */

size_t lt_strlcpy(char *dst, const char *src, size_t size)
{
    if (size == 0)
        return 0;
    size_t srclen = strlen(src);
    size_t n = (srclen >= size) ? size - 1 : srclen;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return srclen;
}

char *lt_trim(char *s)
{
    while (*s != '\0' && isspace((unsigned char)*s))
        s++;
    if (*s == '\0')
        return s;
    char *end = s + strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end))
        *end-- = '\0';
    return s;
}

int lt_parse_int(const char *s, int *out)
{
    if (s == NULL || *s == '\0')
        return -1;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < INT_MIN || v > INT_MAX)
        return -1;
    *out = (int)v;
    return 0;
}

int lt_valid_nick(const char *nick)
{
    if (nick == NULL)
        return 0;
    size_t n = strlen(nick);
    if (n == 0 || n >= LT_MAX_NICK)
        return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)nick[i];
        if (c < 0x20 || c == 0x7f || c == ' ' || c == '\n' || c == '\r')
            return 0;
    }
    return 1;
}

const char *lt_errstr(int err)
{
    static __thread char buf[128];
    const char *s = strerror(err);
    snprintf(buf, sizeof(buf), "%s (errno=%d)", s, err);
    return buf;
}
