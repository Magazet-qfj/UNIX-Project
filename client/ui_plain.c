/*
 * ui_plain.c - 纯命令行前端（无 ncurses 依赖）
 *
 * 适合：ssh 里快速试、脚本化演示、没装 ncurses 的机器。
 */
#include "client.h"

#include <poll.h>

static void print_new_lines(struct lt_client *cl, unsigned long *seen)
{
    unsigned long total = cl->seq;
    if (total <= *seen)
        return;

    unsigned long fresh = total - *seen;
    if (fresh > (unsigned long)cl->nlines)
        fresh = (unsigned long)cl->nlines;

    for (unsigned long k = fresh; k > 0; k--)
        printf("%s\n", cl_line(cl, (int)(k - 1)));
    fflush(stdout);
    *seen = total;
}

static void handle_command(struct lt_client *cl, char *line)
{
    if (strcmp(line, "/quit") == 0) {
        cl_sendf(cl, "QUIT\n");
        cl->quit = 1;
    } else if (strcmp(line, "/list") == 0) {
        cl_sendf(cl, "LIST\n");
    } else if (strcmp(line, "/hist") == 0) {
        cl_sendf(cl, "HIST\n");
    } else if (strncmp(line, "/file ", 6) == 0) {
        cl_sendf(cl, "FILE %s\n", lt_trim(line + 6));
    } else if (strcmp(line, "/help") == 0) {
        printf("命令: /list 在线用户  /hist 历史消息  /file <文件名> 下载  "
               "/quit 退出\n");
    } else {
        printf("未知命令: %s（/help 查看帮助）\n", line);
    }
}

int ui_run_plain(struct lt_client *cl)
{
    printf("LanTalk 命令行模式：直接输入消息回车发送；/help 查看命令，"
           "/quit 退出\n");
    fflush(stdout);

    unsigned long seen = 0;
    char line[1024];

    while (!cl->quit) {
        struct pollfd pfds[2];
        pfds[0].fd      = cl->fd;
        pfds[0].events  = POLLIN;
        pfds[0].revents = 0;
        pfds[1].fd      = STDIN_FILENO;
        pfds[1].events  = POLLIN;
        pfds[1].revents = 0;

        int rc = poll(pfds, 2, 200);
        if (rc < 0 && errno != EINTR) {
            perror("poll");
            break;
        }

        cl_pump(cl, 0);
        print_new_lines(cl, &seen);

        if (rc > 0 && (pfds[1].revents & POLLIN)) {
            if (fgets(line, sizeof(line), stdin) == NULL)
                break;
            size_t n = strlen(line);
            while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
                line[--n] = '\0';
            if (n == 0)
                continue;
            if (line[0] == '/')
                handle_command(cl, line);
            else
                cl_sendf(cl, "MSG %s\n", line);
        }

        if (rc > 0 && (pfds[0].revents & (POLLHUP | POLLERR)))
            break;
    }

    cl_pump(cl, 0);
    print_new_lines(cl, &seen);
    return 0;
}
