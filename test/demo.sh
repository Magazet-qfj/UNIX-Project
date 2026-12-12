#!/usr/bin/env bash
# demo.sh - SimpleChat 一键演示
#
# 用法：
#   bash test/demo.sh
#
# 它会自动：起服务端 -> 起 2 个客户端 -> 互发消息 -> 下载文件 ->
#           打印进程树 / IPC 队列 / 服务端日志 -> 优雅退出
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

PORT=${PORT:-9527}
BIN=./simplechat-server
CLI=./simplechat-client
OUT=$(mktemp -d /tmp/simplechat-demo.XXXXXX)
LOG="$OUT/server.log"

if [ ! -x "$BIN" ] || [ ! -x "$CLI" ]; then
    echo "== 编译 =="
    make -s || exit 1
fi

echo "== 0. 准备共享文件 =="
# 演示用：从空历史开始，避免前几次运行的消息重复出现
rm -f simplechat.db simplechat.db-wal simplechat.db-shm
mkdir -p share
if [ ! -f share/big.bin ]; then
    dd if=/dev/urandom of=share/big.bin bs=1024 count=1024 2>/dev/null
fi
printf 'hello from simplechat\n' > share/hello.txt
ls -l share

echo
echo "== 1. 启动服务端（prefork 2~4 个 worker）=="
"$BIN" -p "$PORT" -n 2 -m 4 -t 4 -c 4 -l "$LOG" -v &
SRV=$!
sleep 1

echo "--- 进程树：1 个 master + N 个 worker ---"
ps -o pid,ppid,stat,cmd -C simplechat-server 2>/dev/null || \
    ps -eo pid,ppid,stat,cmd | grep -E 'simplechat-server' | grep -v grep

echo
echo "== 2. 两个客户端登录并互发消息 =="
(
    sleep 1.5
    printf '大家好，我是 UserA\n'
    sleep 2
    printf '/list\n'
    printf '/hist\n'
    sleep 1
    printf '/quit\n'
) | "$CLI" -H 127.0.0.1 -p "$PORT" -n UserA -P > "$OUT/UserA.log" 2>&1 &
sleep 0.3
(
    sleep 2
    printf '收到，我是 UserB\n'
    sleep 1
    printf '/file hello.txt\n'
    sleep 1
    printf '文件收到啦\n'
    sleep 0.5
    printf '/quit\n'
) | "$CLI" -H 127.0.0.1 -p "$PORT" -n UserB -P -d "$OUT/dl" > "$OUT/UserB.log" 2>&1 &

sleep 7

echo "--- UserA 看到的 ---"
cat "$OUT/UserA.log"
echo "--- UserB 看到的（含文件接收）---"
cat "$OUT/UserB.log"

echo
echo "== 3. 下载结果（sendfile 零拷贝）=="
ls -l "$OUT/dl" 2>/dev/null || echo "(没有下载目录)"
if [ -f "$OUT/dl/hello.txt" ]; then
    echo "内容校验: $(cmp -s share/hello.txt "$OUT/dl/hello.txt" && echo 一致 || echo 不一致)"
fi

echo
echo "== 4. 服务端视角 =="
echo "--- SysV 消息队列（每个 worker 一条）---"
ipcs -q | head -20
echo "--- 服务端日志（节选）---"
grep -E 'worker|上线|sendfile|启动|状态' "$LOG" | tail -15

echo
echo "== 5. 优雅退出 =="
kill -TERM "$SRV" 2>/dev/null
wait "$SRV" 2>/dev/null
sleep 1
echo "--- 进程应为空 ---"
pgrep -l simplechat-server 2>/dev/null || echo "(干净)"
echo "--- IPC 队列（当前用户应已清空）---"
ipcs -q
OWN=$(ipcs -q | awk -v u="$(whoami)" '$3==u {n++} END{print n+0}')
echo "属于 $(whoami) 的队列数: $OWN（正常应为 0）"
if [ "$OWN" -gt 0 ]; then
    echo "残留队列："
    ipcs -q | awk -v u="$(whoami)" '$3==u'
    echo "清理：ipcrm -q <上面第二列的 msqid>"
fi

echo
echo "全部输出保存在: $OUT"
