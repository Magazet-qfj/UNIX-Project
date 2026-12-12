/*
 * ui_curses.c - ncurses 界面客户端
 *
 * 布局：
 *   ┌──────────────────────────────────────────────┐
 *   │ 状态栏：昵称 / 在线人数 / RTT / 时间            │
 *   ├──────────────────────────────────────────────┤
 *   │ 聊天记录（PgUp/PgDn 翻页）                     │
 *   ├──────────────────────────────────────────────┤
 *   │ > 输入框                                       │
 *   └──────────────────────────────────────────────┘
 */
#include "client.h"

#include <ncurses.h>
#include <locale.h>
#include <signal.h>
#include <stdbool.h>

static volatile sig_atomic_t g_stop = 0;

static WINDOW *g_status;
static WINDOW *g_log;
static WINDOW *g_input;
static WINDOW *g_hint;

static int  g_scroll;          /* 0 表示跟随最新 */
static char g_buf[512];
static int  g_len;

static void on_sigint(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void layout_windows(void)
{
    int rows = getmaxy(stdscr);
    int cols = getmaxx(stdscr);

    if (g_status) delwin(g_status);
    if (g_log)    delwin(g_log);
    if (g_input)  delwin(g_input);
    if (g_hint)   delwin(g_hint);

    g_status = newwin(1, cols, 0, 0);
    g_log    = newwin(rows - 3, cols, 1, 0);
    g_input  = newwin(1, cols, rows - 2, 0);
    g_hint   = newwin(1, cols, rows - 1, 0);

    keypad(stdscr, TRUE);
    nodelay(stdscr, TRUE);
}

static void draw_status(struct sc_client *cl)
{
    char ts[16];
    sc_fmt_time(time(NULL), ts, sizeof(ts));

    werase(g_status);
    wattron(g_status, A_REVERSE);
    mvwprintw(g_status, 0, 0, " SimpleChat %s ", SC_VERSION);
    mvwprintw(g_status, 0, 19, "| %s | 在线 %d 人 | RTT %lldms | %s ",
              cl->nick[0] ? cl->nick : "?", cl->nusers,
              (long long)cl->rtt_ms, ts);
    wattroff(g_status, A_REVERSE);
    wrefresh(g_status);
}

static void draw_log(struct sc_client *cl)
{
    int rows = getmaxy(g_log);
    int cols = getmaxx(g_log);

    werase(g_log);

    int avail = rows;
    int last = cl->nlines - 1;
    int drawn = 0;

    /* i=0 是最新的一条，画在最下面；往上依次是更旧的 */
    for (int i = g_scroll; i <= last && drawn < avail; i++, drawn++) {
        const char *s = cl_line(cl, i);
        int len = (int)strlen(s);
        if (len > cols - 1)
            len = cols - 1;
        mvwaddnstr(g_log, avail - 1 - drawn, 0, s, len);
    }
    wrefresh(g_log);
}

static void draw_input(struct sc_client *cl)
{
    int cols = getmaxx(g_input);
    werase(g_input);
    mvwprintw(g_input, 0, 0, "> ");
    int show = g_len;
    int space = cols - 3;
    int off = (show > space) ? show - space : 0;
    if (show > 0)
        waddnstr(g_input, g_buf + off, show - off);
    wmove(g_input, 0, 2 + (show - off));
    wrefresh(g_input);

    werase(g_hint);
    wattron(g_hint, A_DIM);
    mvwaddnstr(g_hint, 0, 0,
               "回车 发送 | /list 在线 | /hist 历史 | /file 文件名 | /quit 退出 | "
               "PgUp/PgDn 翻页 | Ctrl+C 退出", cols - 1);
    wattroff(g_hint, A_DIM);
    wrefresh(g_hint);

    (void)cl;
}

static void submit(struct sc_client *cl)
{
    g_buf[g_len] = '\0';
    if (g_len == 0)
        return;

    char line[512];
    sc_strlcpy(line, g_buf, sizeof(line));
    g_len = 0;
    g_buf[0] = '\0';
    g_scroll = 0;

    if (strcmp(line, "/quit") == 0) {
        cl_sendf(cl, "QUIT\n");
        cl->quit = 1;
    } else if (strcmp(line, "/list") == 0) {
        cl_sendf(cl, "LIST\n");
    } else if (strcmp(line, "/hist") == 0) {
        cl_sendf(cl, "HIST\n");
    } else if (strncmp(line, "/file ", 6) == 0) {
        cl_sendf(cl, "FILE %s\n", sc_trim(line + 6));
    } else if (strcmp(line, "/help") == 0) {
        cl_addline(cl, " * 命令: /list  /hist  /file <文件名>  /quit");
    } else if (line[0] == '/') {
        cl_addline(cl, " * 未知命令: %s", line);
    } else {
        cl_sendf(cl, "MSG %s\n", line);
        if (cl->online) {
            char ts[16];
            sc_fmt_time(time(NULL), ts, sizeof(ts));
            cl_addline(cl, "[%s] %s: %s", ts, cl->nick, line);
        }
    }
}

int ui_run_curses(struct sc_client *cl)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);

    /* 不设置 locale 的话，ncurses 按 C locale 处理，UTF-8 中文会变成乱码 */
    setlocale(LC_ALL, "");

    initscr();
    cbreak();
    noecho();
    curs_set(1);

    layout_windows();

    unsigned long drawn_seq = (unsigned long)-1;
    int64_t last_status = 0;

    bool running = true;
    while (running && !cl->quit && !g_stop) {
        int added = cl_pump(cl, 50);

        int64_t now = sc_now_ms();
        if (now - last_status > 500 || added > 0 ||
            drawn_seq != cl->seq) {
            draw_status(cl);
            draw_log(cl);
            draw_input(cl);
            drawn_seq = cl->seq;
            last_status = now;
        }

        int ch = wgetch(stdscr);
        if (ch == ERR)
            continue;

        if (ch == KEY_RESIZE) {
            layout_windows();
            drawn_seq = (unsigned long)-1;
            continue;
        }

        if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
            submit(cl);
            continue;
        }
        if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
            if (g_len > 0)
                g_buf[--g_len] = '\0';
            continue;
        }
        if (ch == KEY_PPAGE) {
            g_scroll += 10;
            if (g_scroll > cl->nlines - 1)
                g_scroll = (cl->nlines > 0) ? cl->nlines - 1 : 0;
            drawn_seq = (unsigned long)-1;
            continue;
        }
        if (ch == KEY_NPAGE) {
            g_scroll -= 10;
            if (g_scroll < 0)
                g_scroll = 0;
            drawn_seq = (unsigned long)-1;
            continue;
        }
        if (ch == KEY_UP) {
            if (g_scroll < cl->nlines - 1)
                g_scroll++;
            drawn_seq = (unsigned long)-1;
            continue;
        }
        if (ch == KEY_DOWN) {
            if (g_scroll > 0)
                g_scroll--;
            drawn_seq = (unsigned long)-1;
            continue;
        }

        /* 32~255 都收：UTF-8 的中文是多字节，>127 的字节也要保留；
         * 257 以上是 ncurses 的功能键（KEY_MIN），不能当字符插入。 */
        if (ch >= 32 && ch < 256 && ch != 127) {
            if (g_len < (int)sizeof(g_buf) - 1) {
                g_buf[g_len++] = (char)ch;
                g_buf[g_len] = '\0';
            }
        }
    }

    cl_sendf(cl, "QUIT\n");

    delwin(g_status);
    delwin(g_log);
    delwin(g_input);
    delwin(g_hint);
    endwin();
    return 0;
}
