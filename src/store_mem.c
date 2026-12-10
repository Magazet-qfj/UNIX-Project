/*
 * store_mem.c - 纯内存存储后端（不依赖 SQLite 的降级方案）
 *
 * 用途：实验服务器没装 libsqlite3-dev 时，make NO_SQLITE=1 仍可完整演示。
 * 注意：数据在进程内，prefork 的多个 worker 各有一份，重启即丢。
 */
#include "store.h"

#include <pthread.h>

#define MEM_MAX_USERS 128
#define MEM_MAX_MSGS  512

struct mem_user {
    int  used;
    char nick[LT_MAX_NICK];
};

struct mem_msg {
    char   nick[LT_MAX_NICK];
    char   text[LT_MSG_TEXT_MAX];
    time_t ts;
};

static pthread_mutex_t g_mem_lock = PTHREAD_MUTEX_INITIALIZER;
static struct mem_user  g_users[MEM_MAX_USERS];
static struct mem_msg   g_msgs[MEM_MAX_MSGS];
static int              g_msg_count;

struct mem_impl {
    int id;
};

int lt_store_conn_open(struct lt_store_conn *c, const char *dsn)
{
    (void)dsn;
    struct mem_impl *im = calloc(1, sizeof(*im));
    if (im == NULL)
        return -1;
    c->impl = im;
    return 0;
}

void lt_store_conn_close(struct lt_store_conn *c)
{
    if (c != NULL) {
        free(c->impl);
        c->impl = NULL;
    }
}

int lt_store_login(struct lt_store_conn *c, const char *nick, int *uid)
{
    (void)c;
    pthread_mutex_lock(&g_mem_lock);
    int slot = -1;
    for (int i = 0; i < MEM_MAX_USERS; i++) {
        if (g_users[i].used && strcmp(g_users[i].nick, nick) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < MEM_MAX_USERS; i++) {
            if (!g_users[i].used) {
                g_users[i].used = 1;
                lt_strlcpy(g_users[i].nick, nick, sizeof(g_users[i].nick));
                slot = i;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_mem_lock);
    if (slot < 0)
        return -1;
    *uid = slot + 1;
    return 0;
}

int lt_store_save_msg(struct lt_store_conn *c, int uid,
                      const char *nick, const char *text)
{
    (void)c;
    (void)uid;
    pthread_mutex_lock(&g_mem_lock);
    if (g_msg_count >= MEM_MAX_MSGS) {
        memmove(&g_msgs[0], &g_msgs[1],
                sizeof(g_msgs[0]) * (MEM_MAX_MSGS - 1));
        g_msg_count = MEM_MAX_MSGS - 1;
    }
    struct mem_msg *m = &g_msgs[g_msg_count++];
    lt_strlcpy(m->nick, nick, sizeof(m->nick));
    lt_strlcpy(m->text, text, sizeof(m->text));
    m->ts = time(NULL);
    pthread_mutex_unlock(&g_mem_lock);
    return 0;
}

int lt_store_recent(struct lt_store_conn *c, int limit,
                    struct lt_msg_row *rows, int maxrows)
{
    (void)c;
    pthread_mutex_lock(&g_mem_lock);
    int total = g_msg_count;
    int start = (total > maxrows) ? total - maxrows : 0;
    if (limit < maxrows)
        start = (total - limit > start) ? total - limit : start;
    int n = 0;
    for (int i = start; i < total && n < maxrows; i++) {
        lt_strlcpy(rows[n].nick, g_msgs[i].nick, sizeof(rows[n].nick));
        lt_strlcpy(rows[n].text, g_msgs[i].text, sizeof(rows[n].text));
        rows[n].ts = g_msgs[i].ts;
        n++;
    }
    pthread_mutex_unlock(&g_mem_lock);
    return n;
}
