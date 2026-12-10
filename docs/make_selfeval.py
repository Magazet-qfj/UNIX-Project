"""生成 docs/自评表.xlsx"""
import os
from openpyxl import Workbook
from openpyxl.styles import Font, PatternFill, Alignment, Border, Side
from openpyxl.utils import get_column_letter

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                   "docs", "自评表.xlsx")

HEADER_FILL = PatternFill("solid", fgColor="1F3864")
HEADER_FONT = Font(name="微软雅黑", size=11, bold=True, color="FFFFFF")
TITLE_FONT = Font(name="微软雅黑", size=16, bold=True)
BODY_FONT = Font(name="微软雅黑", size=10)
THIN = Side(style="thin", color="B4C6E7")
BORDER = Border(left=THIN, right=THIN, top=THIN, bottom=THIN)
WRAP = Alignment(wrap_text=True, vertical="top")
CENTER = Alignment(horizontal="center", vertical="center")

ROWS = [
    (1, "基础要求", "UNIX 系统下可编译运行", "及格",
     "Makefile:1-78",
     "make 自动探测 sqlite3 / ncurses，缺失时自动降级；gcc 4.8 与 13.2 实测零告警", "0:20"),
    (2, "多线程", "代码中包含多线程部分", "中",
     "src/pool.c:61-164；src/worker.c:302-334",
     "每个 worker 一个固定线程池，承担消息落库、历史查询、模拟延迟", "1:40"),
    (3, "多进程", "代码中包含多进程部分", "中",
     "src/master.c:64-120, 351",
     "master fork 多个 worker，共享监听 fd；SIGCHLD 回收、崩溃自动补位", "0:50"),
    (4, "网络编程", "同步网络代码实现", "中",
     "src/sync_server.c:150-194",
     "-S 模式：阻塞 accept + 每连接一线程，与 epoll 版同协议对照", "5:15"),
    (5, "网络编程", "异步网络代码实现", "中",
     "src/worker.c:830-900",
     "epoll 边缘触发 + 非阻塞读写 + 连接状态机，单线程管多连接", "1:40"),
    (6, "连接管理", "连接池功能实现", "中",
     "src/dbpool.c:40-139",
     "每个 worker 4 个 SQLite 连接，acquire/release，3 秒超时降级", "2:30"),
    (7, "同步机制", "使用锁（如互斥锁、自旋锁等）", "中",
     "src/pool.c:94-130；src/dbpool.c:96-110；src/ipc.c:32-52",
     "任务队列 / 连接池 / 在线表各一把互斥锁；持锁期间不做 I/O、不睡眠", "2:30"),
    (8, "同步机制", "使用条件变量", "中",
     "src/pool.c:37,108；src/dbpool.c:79",
     "not_empty / not_full / available 三个条件变量实现等待与背压", "2:30"),
    (9, "多线程优化", "实现线程池", "良",
     "src/pool.c:61-164",
     "有界队列 + 背压 + 优雅停机；线程结果经 eventfd 回传事件循环", "2:30"),
    (10, "多进程优化", "实现进程池", "良",
     "src/master.c:168-215",
     "按在线人数在 [min,max] 动态扩缩容，主动回收与崩溃拉起区分处理", "4:45"),
    (11, "功能增强", "图形界面（如基于 ncurses、Qt 等）", "良",
     "client/ui_curses.c:155-232",
     "ncurses 三窗格：状态栏 / 聊天区（PgUp 翻页）/ 输入行，自适应窗口大小", "1:40"),
    (12, "功能增强", "延时代码（模拟延迟、心跳机制等）", "良",
     "src/worker.c:748-790；client/client.c:252-255",
     "客户端 3s PING/PONG 并显示 RTT；服务端 30s 无报文踢人；-D 注入模拟延迟", "3:50"),
    (13, "连接池优化", "考虑同步机制（如线程安全设计）", "良",
     "src/dbpool.c:63-94",
     "每个连接同一时刻只被一个线程持有（NOMUTEX），池操作整体加锁", "2:30"),
    (14, "连接池优化", "考虑互斥机制（避免竞态条件）", "良",
     "src/dbpool.c:96-110",
     "free 栈 + 条件变量 + 容量校验，杜绝两个线程拿到同一连接", "2:30"),
    (15, "高级特性", "使用 sendfile 实现零拷贝传输", "优",
     "src/worker.c:173-200",
     "文本缓冲清空后 sendfile，EAGAIN 续传，每次 256KB，用户态不碰文件体", "3:10"),
    (16, "高级特性", "使用 epoll 实现高效 I/O 多路复用", "优",
     "src/worker.c:830-900",
     "epoll_create1 + ET + EPOLLEXCLUSIVE（老内核自动降级为 LT）", "1:40"),
    (17, "高级特性", "使用 prefork 模型（预派生子进程）", "优",
     "src/master.c:64-120, 326",
     "master 先建监听 socket 再 fork，子进程继承 fd 共同 accept", "0:50"),
    (18, "综合设计", "多模块结合（如线程池 + 聊天室 + 连接池）", "优",
     "整体架构（README 架构图 / docs/设计报告.md 第 2 节）",
     "进程池 + epoll + 线程池 + 聊天室 + 连接池 + SysV 消息队列协同工作", "0:00"),
]


def style_header(ws, row, ncols):
    for c in range(1, ncols + 1):
        cell = ws.cell(row=row, column=c)
        cell.fill = HEADER_FILL
        cell.font = HEADER_FONT
        cell.alignment = CENTER
        cell.border = BORDER
    ws.row_dimensions[row].height = 28


def main():
    wb = Workbook()

    # ---------------- Sheet1 自评表 ----------------
    ws = wb.active
    ws.title = "自评表"

    ws.merge_cells("A1:G1")
    ws["A1"] = "LanTalk 项目自评表"
    ws["A1"].font = TITLE_FONT
    ws["A1"].alignment = CENTER
    ws.row_dimensions[1].height = 32

    info = [
        ("A2", "姓名：", "B2", ""),
        ("C2", "学号：", "D2", ""),
        ("E2", "账号：", "F2", ""),
    ]
    for label_cell, label, value_cell, _ in info:
        ws[label_cell] = label
        ws[label_cell].font = Font(name="微软雅黑", size=10, bold=True)
        ws[value_cell].border = Border(bottom=THIN)
    ws.merge_cells("F2:G2")

    ws["A3"] = "项目名称：LanTalk —— 多进程/多线程局域网聊天与文件传输系统"
    ws["A3"].font = BODY_FONT
    ws["A4"] = "代码仓库：https://github.com/Magazet-qfj/UNIX-Project"
    ws["A4"].font = BODY_FONT
    ws["A5"] = "自评等级：优（18 / 18 项）"
    ws["A5"].font = Font(name="微软雅黑", size=11, bold=True, color="C00000")

    header = ["序号", "知识点类别", "具体技术要求或特性", "对应评分等级",
              "实现位置（文件:行）", "关键实现说明", "视频时间点"]
    for i, h in enumerate(header, start=1):
        ws.cell(row=6, column=i, value=h)
    style_header(ws, 6, len(header))

    for idx, row in enumerate(ROWS, start=7):
        for col, val in enumerate(row, start=1):
            cell = ws.cell(row=idx, column=col, value=val)
            cell.font = BODY_FONT
            cell.border = BORDER
            cell.alignment = CENTER if col in (1, 4, 7) else WRAP
        ws.row_dimensions[idx].height = 42

    note_row = 7 + len(ROWS) + 1
    ws.merge_cells(start_row=note_row, start_column=1,
                   end_row=note_row, end_column=7)
    ws.cell(row=note_row, column=1,
            value="评分规则：每一级别至少实现 2 项；使用特征越多，"
                  "在当前级别评分越高。本项目及格 1 项、中 7 项、良 6 项、优 4 项。"
            ).font = Font(name="微软雅黑", size=9, italic=True, color="595959")
    ws.cell(row=note_row, column=1).alignment = WRAP

    widths = [6, 14, 30, 12, 38, 52, 12]
    for i, w in enumerate(widths, start=1):
        ws.column_dimensions[get_column_letter(i)].width = w
    ws.freeze_panes = "A7"

    # ---------------- Sheet2 评级汇总 ----------------
    ws2 = wb.create_sheet("评级汇总")
    ws2["A1"] = "评级对照"
    ws2["A1"].font = TITLE_FONT

    head2 = ["等级", "课程要求", "本项目实现", "实现编号", "是否达标"]
    for i, h in enumerate(head2, start=1):
        ws2.cell(row=3, column=i, value=h)
    style_header(ws2, 3, len(head2))

    data2 = [
        ("及格", "第 1 项", "1 项", "1", "是"),
        ("中", "第 2-8 项中至少 2 项", "7 项（全覆盖）", "2,3,4,5,6,7,8", "是"),
        ("良", "第 9-14 项中至少 2 项", "6 项（全覆盖）", "9,10,11,12,13,14", "是"),
        ("优", "第 15-18 项中至少 2 项", "4 项（全覆盖）", "15,16,17,18", "是"),
    ]
    for r, row in enumerate(data2, start=4):
        for c, val in enumerate(row, start=1):
            cell = ws2.cell(row=r, column=c, value=val)
            cell.font = BODY_FONT
            cell.border = BORDER
            cell.alignment = CENTER if c != 2 else WRAP

    ws2["A9"] = "结论"
    ws2["A9"].font = Font(name="微软雅黑", size=11, bold=True)
    ws2["B9"] = "四个级别全部达标，且每个级别都做到了全项覆盖，自评「优」。"
    ws2["B9"].font = BODY_FONT

    for i, w in enumerate([10, 30, 24, 26, 10], start=1):
        ws2.column_dimensions[get_column_letter(i)].width = w

    # ---------------- Sheet3 运行与验证 ----------------
    ws3 = wb.create_sheet("运行与验证")
    ws3["A1"] = "运行方式与验证记录"
    ws3["A1"].font = TITLE_FONT

    lines = [
        ("编译", "make"),
        ("查看依赖探测", "make info"),
        ("启动服务端", "./lantalk-server -v"),
        ("客户端（图形）", "./lantalk-client -H 127.0.0.1 -p 9527 -n alice"),
        ("客户端（命令行）", "./lantalk-client -H 127.0.0.1 -p 9527 -n bob -P"),
        ("同步版对比", "./lantalk-server -S -p 9528 -v"),
        ("一键演示", "make demo"),
        ("最小依赖构建", "make NO_SQLITE=1 NO_CURSES=1"),
        ("", ""),
        ("验证环境 1", "x86-64 Linux，gcc 13.2：服务端/客户端/界面/SQLite 四个编译单元零告警"),
        ("验证环境 2", "x86-64 Linux，gcc 4.8.3（模拟 CentOS 7）：同样零告警"),
        ("端到端测试", "fork 真实 master+2 worker，3 客户端完成 登录/广播/列表/历史/"
                       "文件(sendfile)/心跳/优雅退出，全部通过"),
        ("", ""),
        ("待填写", "姓名、学号、账号、AtomGit 仓库地址；录屏后核对视频时间点"),
    ]
    r = 3
    for key, val in lines:
        ws3.cell(row=r, column=1, value=key).font = Font(name="微软雅黑", size=10, bold=True)
        ws3.cell(row=r, column=2, value=val).font = BODY_FONT
        ws3.cell(row=r, column=1).alignment = WRAP
        ws3.cell(row=r, column=2).alignment = WRAP
        r += 1

    ws3.column_dimensions["A"].width = 20
    ws3.column_dimensions["B"].width = 90

    wb.save(OUT)
    print("written:", OUT)


if __name__ == "__main__":
    main()
