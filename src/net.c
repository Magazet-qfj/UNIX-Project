/*
 * net.c - 套接字基础设施
 */
#include "net.h"

int sc_set_nonblock(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

int sc_set_cloexec(int fd)
{
    int flags = fcntl(fd, F_GETFD, 0);
    if (flags < 0)
        return -1;
    return fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

int sc_set_nodelay(int fd)
{
    int on = 1;
    return setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
}

int sc_tcp_listen(const char *bind_addr, int port, int backlog,
                  int reuseport, char *err, size_t errlen)
{
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((uint16_t)port);

    if (bind_addr == NULL || bind_addr[0] == '\0' ||
        strcmp(bind_addr, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (inet_pton(AF_INET, bind_addr, &addr.sin_addr) != 1) {
        snprintf(err, errlen, "非法监听地址: %s", bind_addr);
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        snprintf(err, errlen, "socket: %s", strerror(errno));
        return -1;
    }
    sc_set_cloexec(fd);

    int on = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) < 0) {
        snprintf(err, errlen, "SO_REUSEADDR: %s", strerror(errno));
        close(fd);
        return -1;
    }
#ifdef SO_REUSEPORT
    if (reuseport) {
        if (setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) < 0) {
            snprintf(err, errlen, "SO_REUSEPORT: %s", strerror(errno));
            close(fd);
            return -1;
        }
    }
#else
    (void)reuseport;
#endif

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        snprintf(err, errlen, "bind %s:%d: %s", bind_addr, port,
                 strerror(errno));
        close(fd);
        return -1;
    }
    if (listen(fd, backlog) < 0) {
        snprintf(err, errlen, "listen: %s", strerror(errno));
        close(fd);
        return -1;
    }
    if (sc_set_nonblock(fd) < 0) {
        snprintf(err, errlen, "nonblock: %s", strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

static int wait_fd(int fd, short events, int timeout_ms)
{
    struct pollfd pfd;
    pfd.fd      = fd;
    pfd.events  = events;
    pfd.revents = 0;

    int rc;
    do {
        rc = poll(&pfd, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);

    if (rc <= 0)
        return rc;
    if (pfd.revents & POLLNVAL)
        return -1;
    /* POLLERR 也返回 1，让调用方用 SO_ERROR 读到真实原因 */
    return 1;
}

int sc_tcp_connect(const char *host, int port, int timeout_ms,
                   char *err, size_t errlen)
{
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((uint16_t)port);

    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        snprintf(err, errlen, "非法服务器地址: %s", host);
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        snprintf(err, errlen, "socket: %s", strerror(errno));
        return -1;
    }
    sc_set_cloexec(fd);
    sc_set_nodelay(fd);

    if (timeout_ms <= 0) {
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            snprintf(err, errlen, "connect: %s", strerror(errno));
            close(fd);
            return -1;
        }
        return fd;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        snprintf(err, errlen, "fcntl: %s", strerror(errno));
        close(fd);
        return -1;
    }

    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        snprintf(err, errlen, "connect: %s", strerror(errno));
        close(fd);
        return -1;
    }
    if (rc < 0) {
        rc = wait_fd(fd, POLLOUT, timeout_ms);
        if (rc == 0) {
            snprintf(err, errlen, "connect 超时（%d ms）", timeout_ms);
            close(fd);
            return -1;
        }
        if (rc < 0) {
            snprintf(err, errlen, "connect: %s", strerror(errno));
            close(fd);
            return -1;
        }
        int soerr = 0;
        socklen_t slen = sizeof(soerr);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) < 0 ||
            soerr != 0) {
            snprintf(err, errlen, "connect: %s", strerror(soerr));
            close(fd);
            return -1;
        }
    }

    if (fcntl(fd, F_SETFL, flags) < 0) {
        snprintf(err, errlen, "fcntl: %s", strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

const char *sc_sock_ntop(const struct sockaddr *sa, socklen_t salen,
                         char *buf, size_t buflen)
{
    if (sa == NULL) {
        sc_strlcpy(buf, "?", buflen);
        return buf;
    }
    if (sa->sa_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)sa;
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip));
        snprintf(buf, buflen, "%s:%d", ip, ntohs(sin->sin_port));
    } else {
        sc_strlcpy(buf, "?", buflen);
    }
    (void)salen;
    return buf;
}

ssize_t sc_read_full(int fd, void *buf, size_t n)
{
    size_t got = 0;
    char *p = buf;
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r == 0)
            break;
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        got += (size_t)r;
    }
    return (ssize_t)got;
}

ssize_t sc_write_full(int fd, const void *buf, size_t n)
{
    size_t sent = 0;
    const char *p = buf;
    while (sent < n) {
        ssize_t w = write(fd, p + sent, n - sent);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        sent += (size_t)w;
    }
    return (ssize_t)sent;
}

ssize_t sc_read_line(int fd, char *buf, size_t cap)
{
    size_t used = 0;
    while (used + 1 < cap) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r == 0) {
            if (used == 0)
                return 0;
            break;
        }
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (c == '\n')
            break;
        if (c == '\r')
            continue;
        buf[used++] = c;
    }
    buf[used] = '\0';
    return (ssize_t)used;
}
