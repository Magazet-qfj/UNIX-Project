# LanTalk · 多进程/多线程局域网聊天与文件传输系统

> 《UNIX 程序设计》期末自选项目（考查）
> 语言/平台：C（POSIX）+ Linux；约 3600 行源码，零第三方框架。
>
> 代码仓库：<https://github.com/Magazet-qfj/UNIX-Project>

LanTalk 是一个可以在局域网里聊天、传文件的服务器 + 客户端。它把课程里
「文件 I/O → 进程 → 线程 → IPC」这条主线拼成了一个真正能跑的系统：

```
                 ┌──────────── master（prefork 进程池）────────────┐
                 │  fork / 回收 / 崩溃重启 / 按负载动态扩缩容        │
                 └───────┬──────────────┬───────────────┬──────────┘
                    worker#0        worker#1        worker#N
                 ┌──────────┐   ┌──────────┐   ┌──────────┐
                 │  epoll   │   │  epoll   │   │  epoll   │   ← 边缘触发、非阻塞
                 │ 事件循环  │   │          │   │          │
                 └────┬─────┘   └────┬─────┘   └────┬─────┘
                      │   共享内存在线表 + SysV 消息队列（跨进程广播）
                 ┌────▼─────────────▼──────────────▼─────┐
                 │ 线程池：有界任务队列（mutex + cond）    │
                 │   ├─ 消息落库 / 历史查询 → DB 连接池    │
                 │   └─ 模拟延迟                          │
                 └────────────────────────────────────────┘
      ncurses 客户端  ←→  同步阻塞 socket 客户端（-P 命令行模式）
```

## 一、功能与评分点

| 序号 | 评分特征 | 本项目实现 | 位置 |
|---|---|---|---|
| 1 | UNIX 下可编译运行 | `make` 一键构建，Linux 上实测 | [Makefile](Makefile) |
| 2 | 多线程 | 每个 worker 一个固定线程池 | `src/pool.c` |
| 3 | 多进程 | master + N 个 worker | `src/master.c` |
| 4 | 同步网络 | `--sync` 模式：阻塞 accept + 每连接一线程 | `src/sync_server.c` |
| 5 | 异步网络 | epoll 边缘触发 + 非阻塞读写 + 状态机 | `src/worker.c` |
| 6 | 连接池 | 数据库连接池（每 worker 独立） | `src/dbpool.c` |
| 7 | 锁 | 互斥锁保护任务队列、连接池、共享在线表 | `src/pool.c` `src/dbpool.c` `src/ipc.c` |
| 8 | 条件变量 | 队列非空/非满、连接池可用 | `src/pool.c` `src/dbpool.c` |
| 9 | 线程池 | 有界队列 + 背压 + 优雅停机 | `src/pool.c` |
| 10 | 进程池 | 按在线人数在 `[min,max]` 间扩缩容、自动拉起 | `src/master.c` |
| 11 | 图形界面 | ncurses 三窗格客户端（状态/聊天/输入） | `client/ui_curses.c` |
| 12 | 延时/心跳 | 客户端 3s 心跳、RTT 显示、服务端 30s 超时踢人、`-D` 模拟延迟 | `src/worker.c` |
| 13 | 连接池同步 | 每线程独占连接，池操作全程持锁 | `src/dbpool.c` |
| 14 | 连接池互斥 | free 栈 + 条件变量，杜绝两个线程拿到同一连接 | `src/dbpool.c` |
| 15 | sendfile 零拷贝 | `sendfile(2)` 直接在内核里搬文件 | `src/worker.c` |
| 16 | epoll | `epoll_create1` + ET + `EPOLLEXCLUSIVE`（老内核自动降级） | `src/worker.c` |
| 17 | prefork | master 先 fork 再让 worker 共享监听 fd | `src/master.c` |
| 18 | 多模块结合 | 线程池 + 聊天室 + 连接池 + IPC 协同 | 整体 |

## 二、快速开始

### 依赖

- Linux（x86-64 实测；gcc 4.8+ 即可）
- `make`、`pthread`
- 可选：`libsqlite3-dev`（没有会自动降级为内存存储）
- 可选：`libncurses-dev`（没有会自动降级为命令行客户端）

### 编译

```bash
make            # 生成 lantalk-server 和 lantalk-client
make info       # 查看自动探测结果（SQLite / ncurses 是否可用）
make NO_SQLITE=1 NO_CURSES=1    # 强制最小依赖构建
```

### 运行

```bash
mkdir -p share && echo hello > share/hello.txt

# 服务端：2~8 个 worker，每个 4 线程 + 4 个数据库连接
./lantalk-server -v

# 进程池与扩缩容参数：-n 最少 / -m 最多 / -H 扩容阈值 / -L 缩容阈值
./lantalk-server -n 1 -m 4 -H 3 -L 2 -v

# 客户端 A（图形界面）
./lantalk-client -H 127.0.0.1 -p 9527 -n alice

# 客户端 B（命令行模式，适合 ssh / 脚本）
./lantalk-client -H 127.0.0.1 -p 9527 -n bob -P
```

客户端命令：

```
直接输入文字        发送聊天
/list               在线用户
/hist               最近 20 条历史消息
/file <文件名>       从服务器的 share/ 目录下载（sendfile）
/quit               退出
```

### 同步版对比

```bash
./lantalk-server -S -p 9528 -v     # 阻塞 accept + 每连接一个线程
```

### 一键演示

```bash
make demo        # 起服务端、两个客户端、传文件、打印进程/队列/日志、优雅退出
```

## 三、目录结构

```
Project/
├── Makefile                 # 自动探测 sqlite3 / ncurses
├── README.md
├── include/                 # 公共头文件
│   ├── lantalk.h            # 配置、日志、缓冲区、时间
│   ├── net.h                # 套接字封装
│   ├── proto.h              # 线路协议
│   ├── pool.h               # 线程池
│   ├── store.h              # 存储后端 + 连接池接口
│   ├── shared.h             # 共享内存 + 消息队列
│   └── server.h
├── src/
│   ├── main.c               # 命令行参数
│   ├── master.c             # prefork 进程池、信号、扩缩容
│   ├── worker.c             # epoll 事件循环、协议、sendfile、心跳
│   ├── sync_server.c        # 同步阻塞版（对比用）
│   ├── pool.c               # 线程池
│   ├── dbpool.c             # 数据库连接池
│   ├── store_sqlite.c       # SQLite 后端
│   ├── store_mem.c          # 内存降级后端
│   ├── ipc.c                # 共享内存 + SysV 消息队列
│   ├── net.c                # socket 辅助
│   └── common.c             # 配置 / 日志 / 缓冲
├── client/
│   ├── client.c             # 连接、协议解析、环形记录
│   ├── ui_curses.c          # ncurses 界面
│   └── ui_plain.c           # 命令行界面
├── share/                   # 对外共享的文件
├── test/demo.sh             # 一键演示脚本
└── docs/                    # 设计报告、自查表、视频分镜
```

## 四、线路协议

一行一条控制报文（`\n` 结尾，UTF-8），文件体是紧跟其后的裸字节。

| 方向 | 报文 | 说明 |
|---|---|---|
| C→S | `LOGIN <nick>` | 登录，昵称 1~31 个可见字符 |
| C→S | `MSG <text>` | 广播聊天 |
| C→S | `LIST` / `HIST` | 在线用户 / 手动拉最近 20 条历史 |
| C→S | `FILE <name>` | 请求下载 `share/<name>` |
| C→S | `PING <seq>` | 心跳，`seq` 是客户端毫秒时间戳 |
| S→C | `WELCOME <nick>` | 登录成功 |
| S→C | `SYS <text>` / `ERR <code> <text>` | 系统提示 / 错误 |
| S→C | `MSG <seq> <nick> <text>` | 聊天，`seq` 为全局递增序号 |
| S→C | `USR <n> <nick…>` | 在线列表 |
| S→C | `HIST <nick> <text>` … `HISTEND` | 历史消息；登录后会自动推一次（不带 HISTEND） |
| S→C | `FILE <name> <size>` + 裸字节 | 文件头，随后 `size` 字节文件内容 |
| S→C | `PONG <seq>` | 心跳回应 |

命令大小写敏感，全部大写。可以直接用 `nc` / `telnet` 手敲验证：

```bash
printf 'LOGIN test\nMSG hi\nQUIT\n' | nc 127.0.0.1 9527
```

## 五、已验证环境

因为开发机是 Windows，本项目用 Compiler Explorer 的 x86-64 Linux gcc 做了
真实编译与运行校验（脚本见仓库外的 `.check/`，不随工程提交）：

- gcc 13.2 + glibc（Ubuntu 24.04 环境）：4 个编译单元 `-Wall -Wextra` 零告警
- gcc 4.8.3（模拟 CentOS 7）：同样零告警，确认没用到新语法
- AddressSanitizer + UndefinedBehaviorSanitizer：同一套端到端测试重跑，无越界/无未定义行为
- 端到端测试：真实 fork 出 master + 2 个 worker，3 个客户端完成
  LOGIN / 跨进程广播 / LIST / HIST / FILE(sendfile 校验字节) / PING / SIGTERM 优雅退出，
  全部通过

你在实验室服务器上执行 `make && make demo` 即可复现；若编译器/库版本有差异，
`make NO_SQLITE=1 NO_CURSES=1` 是最小依赖路径。

## 六、常见问题

Q：`bind: Address already in use`？
换端口 `-p 9600`，或 `pkill -x lantalk-server`。

Q：没有 libsqlite3-dev？
`make` 会自动切到内存存储（日志里没有 SQLite 相关报错即可）；
也可以显式 `make NO_SQLITE=1`。

Q：没有 ncurses？
客户端自动退回命令行模式；或 `make NO_CURSES=1`。

Q：`ipcs -q` 里有一堆队列？
正常退出（Ctrl+C / SIGTERM）会 `msgctl(IPC_RMID)` 清理；
异常断电才会残留，用 `ipcrm -q <msqid>` 手工删。

Q：服务器在云主机上，客户端连不上？
确认安全组放行端口；`-b 0.0.0.0` 是默认值。

## 七、文档

- [设计报告](docs/设计报告.md)：架构、并发正确性、与课程实验的对应
- [自查表](docs/自查表.xlsx)：18 项特征 → 是否达成 → 视频时间点
- [视频分镜脚本](docs/视频分镜脚本.md)：录屏时照着念
- [提交说明](docs/提交说明.md)：仓库、视频、自查表怎么交
