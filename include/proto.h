/*
 * proto.h - SimpleChat 线路协议
 *
 * 一行一条控制报文，文件体是紧跟其后的裸字节，方便用 nc/telnet 调试。
 *
 * 客户端 -> 服务端
 *   LOGIN <nick>            登录（nick 需通过 sc_valid_nick）
 *   MSG <text...>           广播聊天
 *   LIST                    请求在线用户
 *   HIST                    请求最近 20 条历史消息
 *   FILE <name>             请求下载 share 目录下的文件
 *   PING <seq>              心跳（seq 为客户端毫秒时间戳）
 *   QUIT                    主动退出
 *
 * 服务端 -> 客户端
 *   WELCOME <nick>          登录成功
 *   ERR <code> <text>       出错
 *   SYS <text>              系统提示
 *   MSG <nick> <text>       聊天广播
 *   USR <n> <nick1> ... <nickn>
 *   HIST <nick> <text>      历史（多条，最后跟 HISTEND）
 *   HISTEND
 *   FILE <name> <size>      随后紧跟 size 字节裸数据
 *   PONG <seq>              心跳回应
 *   PING <seq>              服务端探活（客户端回 PONG）
 */
#ifndef SIMPLECHAT_PROTO_H
#define SIMPLECHAT_PROTO_H

#include "simplechat.h"

#define SC_PROTO_MAX_NICK   SC_MAX_NICK
#define SC_PROTO_MAX_FILE   SC_MAX_LINE
#define SC_HIST_LIMIT       20

#endif /* SIMPLECHAT_PROTO_H */
