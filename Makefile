# SimpleChat - 多进程/多线程局域网聊天与文件传输系统
#
# 依赖（Linux）：
#   gcc / make / pthread
#   sqlite3 开发库（可选，没有则自动降级为内存存储）
#   ncurses 开发库（可选，没有则客户端自动只用命令行模式）
#
# 常用：
#   make                 编译服务端 + 客户端
#   make NO_SQLITE=1     强制使用内存存储后端
#   make NO_CURSES=1     不编译 ncurses 界面
#   make clean

CC       ?= gcc
CFLAGS   ?= -O2 -g
CFLAGS   += -std=gnu99 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE \
            -D_FILE_OFFSET_BITS=64 -Iinclude
LDFLAGS  ?=
LDLIBS   += -pthread

# ---------- 依赖探测 ----------
HAVE_SQLITE := $(shell pkg-config --exists sqlite3 2>/dev/null && echo yes || echo no)
ifeq ($(HAVE_SQLITE),no)
HAVE_SQLITE := $(shell echo 'int main(void){return 0;}' | $(CC) -x c - -lsqlite3 -o /dev/null 2>/dev/null && echo yes || echo no)
endif

HAVE_CURSES := $(shell pkg-config --exists ncursesw 2>/dev/null && echo yes || echo no)
ifeq ($(HAVE_CURSES),no)
HAVE_CURSES := $(shell pkg-config --exists ncurses 2>/dev/null && echo yes || echo no)
endif

ifeq ($(NO_SQLITE),1)
HAVE_SQLITE := no
endif
ifeq ($(NO_CURSES),1)
HAVE_CURSES := no
endif

# ---------- 源文件 ----------
COMMON_SRC := src/common.c src/net.c
SERVER_SRC := $(COMMON_SRC) src/main.c src/master.c src/worker.c \
              src/pool.c src/dbpool.c src/ipc.c src/sync_server.c

ifeq ($(HAVE_SQLITE),yes)
SERVER_SRC += src/store_sqlite.c
CFLAGS     += $(shell pkg-config --cflags sqlite3 2>/dev/null)
LDLIBS     += -lsqlite3
else
SERVER_SRC += src/store_mem.c
CFLAGS     += -DSC_NO_SQLITE
endif

CLIENT_SRC := client/client.c client/ui_plain.c $(COMMON_SRC)
ifeq ($(HAVE_CURSES),yes)
CLIENT_SRC += client/ui_curses.c
CFLAGS     += $(shell pkg-config --cflags ncursesw 2>/dev/null || \
                     pkg-config --cflags ncurses 2>/dev/null)
LDLIBS     += $(shell pkg-config --libs ncursesw 2>/dev/null || echo -lncurses)
else
CFLAGS     += -DSC_NO_CURSES
endif

SERVER_OBJ := $(SERVER_SRC:.c=.o)
CLIENT_OBJ := $(CLIENT_SRC:.c=.o)

# ---------- 目标 ----------
.PHONY: all clean run sync demo info

all: simplechat-server simplechat-client

simplechat-server: $(SERVER_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

simplechat-client: $(CLIENT_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

info:
	@echo "SQLite 后端 : $(HAVE_SQLITE)"
	@echo "ncurses 界面: $(HAVE_CURSES)"

run: simplechat-server
	./simplechat-server -v

sync: simplechat-server
	./simplechat-server -S -p 9528 -v

demo: all
	@bash test/demo.sh

clean:
	rm -f $(SERVER_OBJ) $(CLIENT_OBJ) simplechat-server simplechat-client
	rm -f src/*.o client/*.o
