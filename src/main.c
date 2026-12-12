/*
 * main.c - 服务器命令行入口
 */
#include "server.h"
#include "net.h"
#include "shared.h"

#include <getopt.h>
#include <signal.h>

static void usage(const char *prog)
{
    printf("SimpleChat %s  -  多进程/多线程局域网聊天与文件传输\n\n", SC_VERSION);
    printf("用法: %s [选项]\n\n", prog);
    printf("  -p, --port N        监听端口（默认 %d）\n", SC_DEFAULT_PORT);
    printf("  -b, --bind ADDR     绑定地址（默认 0.0.0.0）\n");
    printf("  -s, --share DIR     共享文件目录（默认 ./share）\n");
    printf("  -f, --db FILE       SQLite 数据库文件（默认 ./simplechat.db）\n");
    printf("  -l, --log FILE      日志文件（默认输出到终端）\n");
    printf("  -n, --min N         进程池下限（默认 2）\n");
    printf("  -m, --max N         进程池上限（默认 8，最多 %d）\n", SC_MAX_WORKERS);
    printf("  -t, --threads N     每个 worker 的线程池大小（默认 4）\n");
    printf("  -H, --high N        平均每 worker 超过 N 个连接就扩容（默认 40）\n");
    printf("  -L, --low N         平均每 worker 低于 N 个连接就缩容（默认 8）\n");
    printf("  -c, --connpool N    每个 worker 的数据库连接池大小（默认 4）\n");
    printf("  -D, --delay MS      模拟处理延迟毫秒（演示用，默认 0）\n");
    printf("  -i, --idle SEC      心跳超时秒数（默认 30）\n");
    printf("  -d, --daemon        后台运行（两次 fork + setsid）\n");
    printf("  -S, --sync          启动同步阻塞版服务器（每连接一线程）\n");
    printf("  -v, --verbose       输出调试日志\n");
    printf("  -h, --help          显示帮助\n");
}

int main(int argc, char **argv)
{
    struct sc_config cfg;
    sc_config_defaults(&cfg);

    int sync_mode = 0;
    int opt;
    static struct option longopts[] = {
        {"port",     required_argument, NULL, 'p'},
        {"bind",     required_argument, NULL, 'b'},
        {"share",    required_argument, NULL, 's'},
        {"db",       required_argument, NULL, 'f'},
        {"log",      required_argument, NULL, 'l'},
        {"min",      required_argument, NULL, 'n'},
        {"max",      required_argument, NULL, 'm'},
        {"threads",  required_argument, NULL, 't'},
        {"high",     required_argument, NULL, 'H'},
        {"low",      required_argument, NULL, 'L'},
        {"connpool", required_argument, NULL, 'c'},
        {"delay",    required_argument, NULL, 'D'},
        {"idle",     required_argument, NULL, 'i'},
        {"daemon",   no_argument,       NULL, 'd'},
        {"sync",     no_argument,       NULL, 'S'},
        {"verbose",  no_argument,       NULL, 'v'},
        {"help",     no_argument,       NULL, 'h'},
        {NULL, 0, NULL, 0}
    };

    while ((opt = getopt_long(argc, argv, "p:b:s:f:l:n:m:t:H:L:c:D:i:dSvh",
                              longopts, NULL)) != -1) {
        switch (opt) {
        case 'p':
            if (sc_parse_int(optarg, &cfg.port) < 0 || cfg.port <= 0 ||
                cfg.port > 65535) {
                fprintf(stderr, "端口非法: %s\n", optarg);
                return 1;
            }
            break;
        case 'b':
            sc_strlcpy(cfg.bind_addr, optarg, sizeof(cfg.bind_addr));
            break;
        case 's':
            sc_strlcpy(cfg.share_dir, optarg, sizeof(cfg.share_dir));
            break;
        case 'f':
            sc_strlcpy(cfg.db_path, optarg, sizeof(cfg.db_path));
            break;
        case 'l':
            sc_strlcpy(cfg.log_path, optarg, sizeof(cfg.log_path));
            break;
        case 'n':
            if (sc_parse_int(optarg, &cfg.min_workers) < 0)
                return 1;
            break;
        case 'm':
            if (sc_parse_int(optarg, &cfg.max_workers) < 0)
                return 1;
            break;
        case 't':
            if (sc_parse_int(optarg, &cfg.threads_per_worker) < 0)
                return 1;
            break;
        case 'c':
            if (sc_parse_int(optarg, &cfg.db_pool_size) < 0)
                return 1;
            break;
        case 'H':
            if (sc_parse_int(optarg, &cfg.scale_high) < 0)
                return 1;
            break;
        case 'L':
            if (sc_parse_int(optarg, &cfg.scale_low) < 0)
                return 1;
            break;
        case 'D':
            if (sc_parse_int(optarg, &cfg.delay_ms) < 0)
                return 1;
            break;
        case 'i':
            if (sc_parse_int(optarg, &cfg.idle_timeout) < 0)
                return 1;
            break;
        case 'd':
            cfg.daemonize = 1;
            break;
        case 'S':
            sync_mode = 1;
            break;
        case 'v':
            cfg.verbose = 1;
            break;
        case 'h':
            usage(argv[0]);
            return 0;
        default:
            usage(argv[0]);
            return 1;
        }
    }

    if (cfg.min_workers < 1)
        cfg.min_workers = 1;
    if (cfg.max_workers < cfg.min_workers)
        cfg.max_workers = cfg.min_workers;
    if (cfg.threads_per_worker < 1)
        cfg.threads_per_worker = 1;
    if (cfg.db_pool_size < 1)
        cfg.db_pool_size = 1;
    if (cfg.scale_high < 1)
        cfg.scale_high = 1;
    if (cfg.scale_low < 0)
        cfg.scale_low = 0;

    if (sync_mode) {
        if (cfg.log_path[0] != '\0')
            sc_log_init(cfg.log_path,
                        cfg.verbose ? SC_LOG_DEBUG : SC_LOG_INFO, 1);
        else
            sc_log_init(NULL, cfg.verbose ? SC_LOG_DEBUG : SC_LOG_INFO, 1);
        return (sc_sync_server_run(&cfg) == 0) ? 0 : 1;
    }

    return (sc_master_run(&cfg) == 0) ? 0 : 1;
}
