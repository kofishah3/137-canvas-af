/*
   Cross-platform TCP socket compatibility helpers (Windows Winsock2 & POSIX).

   IMPORTANT: On Windows, this header includes <winsock2.h> (which pulls in
   <windows.h>). Only include this in networking .c files—never alongside
   "raylib.h" in GUI files, to avoid Win32/Raylib symbol name collisions.
 */
#ifndef NET_COMPAT_H
#define NET_COMPAT_H

#include <stddef.h>
#include <limits.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

typedef SOCKET net_socket_t;
typedef int net_socklen_t;
#define NET_INVALID_SOCKET INVALID_SOCKET
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

typedef int net_socket_t;
typedef socklen_t net_socklen_t;
#define NET_INVALID_SOCKET (-1)
#endif

static inline int net_platform_init(void)
{
#ifdef _WIN32
    WSADATA wsa;
    return (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) ? 0 : -1;
#else
    return 0;
#endif
}

static inline void net_platform_cleanup(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

static inline void net_close_socket(net_socket_t sock)
{
    if (sock == NET_INVALID_SOCKET)
    {
        return;
    }
#ifdef _WIN32
    closesocket(sock);
#else
    close(sock);
#endif
}

static inline int net_set_nonblocking(net_socket_t sock, int nonblocking)
{
    if (sock == NET_INVALID_SOCKET)
    {
        return -1;
    }
#ifdef _WIN32
    u_long mode = nonblocking ? 1UL : 0UL;
    return (ioctlsocket(sock, (long)FIONBIO, &mode) == 0) ? 0 : -1;
#else
    int flags = fcntl(sock, F_GETFL, 0);
    if (flags < 0)
    {
        return -1;
    }
    if (nonblocking)
    {
        flags |= O_NONBLOCK;
    }
    else
    {
        flags &= ~O_NONBLOCK;
    }
    return (fcntl(sock, F_SETFL, flags) == 0) ? 0 : -1;
#endif
}

static inline int net_set_nodelay(net_socket_t sock, int enabled)
{
    int flag = enabled ? 1 : 0;
#ifdef _WIN32
    return (setsockopt(sock, IPPROTO_TCP, TCP_NODELAY,
                       (const char *)&flag, (int)sizeof(flag)) == 0)
               ? 0
               : -1;
#else
    return (setsockopt(sock, IPPROTO_TCP, TCP_NODELAY,
                       &flag, (socklen_t)sizeof(flag)) == 0)
               ? 0
               : -1;
#endif
}

static inline int net_set_nosigpipe(net_socket_t sock)
{
#if defined(SO_NOSIGPIPE) && !defined(_WIN32)
    int flag = 1;
    return (setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE,
                       &flag, (socklen_t)sizeof(flag)) == 0)
               ? 0
               : -1;
#else
    (void)sock;
    return 0;
#endif
}

static inline int net_set_broadcast(net_socket_t sock, int enabled)
{
    int flag = enabled ? 1 : 0;
#ifdef _WIN32
    return (setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
                       (const char *)&flag, (int)sizeof(flag)) == 0)
               ? 0
               : -1;
#else
    return (setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
                       &flag, (socklen_t)sizeof(flag)) == 0)
               ? 0
               : -1;
#endif
}

static inline int net_last_error(void)
{
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

static inline int net_err_would_block(int err)
{
#ifdef _WIN32
    return (err == WSAEWOULDBLOCK);
#else
    return (err == EAGAIN || err == EWOULDBLOCK);
#endif
}

static inline int net_err_in_progress(int err)
{
#ifdef _WIN32
    return (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS);
#else
    return (err == EINPROGRESS);
#endif
}

static inline int net_err_interrupted(int err)
{
#ifdef _WIN32
    return (err == WSAEINTR);
#else
    return (err == EINTR);
#endif
}

static inline int net_get_socket_error(net_socket_t sock, int *out_err)
{
    int err = 0;
    net_socklen_t len = (net_socklen_t)sizeof(err);
#ifdef _WIN32
    int rc = getsockopt(sock, SOL_SOCKET, SO_ERROR, (char *)&err, &len);
#else
    int rc = getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &len);
#endif
    if (rc != 0)
    {
        return -1;
    }
    if (out_err != NULL)
    {
        *out_err = err;
    }
    return 0;
}

static inline int net_send(net_socket_t sock, const void *buf, size_t len)
{
    if (len == 0)
    {
        return 0;
    }
    int chunk = (len > (size_t)INT_MAX) ? INT_MAX : (int)len;
#ifdef _WIN32
    return send(sock, (const char *)buf, chunk, 0);
#else
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    ssize_t n = send(sock, buf, (size_t)chunk, flags);
    return (n < 0) ? -1 : (int)n;
#endif
}

static inline int net_recv(net_socket_t sock, void *buf, size_t len)
{
    if (len == 0)
    {
        return 0;
    }
    int chunk = (len > (size_t)INT_MAX) ? INT_MAX : (int)len;
#ifdef _WIN32
    return recv(sock, (char *)buf, chunk, 0);
#else
    ssize_t n = recv(sock, buf, (size_t)chunk, 0);
    return (n < 0) ? -1 : (int)n;
#endif
}

static inline int net_sendto(net_socket_t sock, const void *buf, size_t len,
                             const struct sockaddr *dst, net_socklen_t dst_len)
{
    if (len == 0)
    {
        return 0;
    }
    int chunk = (len > (size_t)INT_MAX) ? INT_MAX : (int)len;
#ifdef _WIN32
    return sendto(sock, (const char *)buf, chunk, 0, dst, dst_len);
#else
    ssize_t n = sendto(sock, buf, (size_t)chunk, 0, dst, dst_len);
    return (n < 0) ? -1 : (int)n;
#endif
}

static inline int net_recvfrom(net_socket_t sock, void *buf, size_t len,
                               struct sockaddr *src, net_socklen_t *src_len)
{
    if (len == 0)
    {
        return 0;
    }
    int chunk = (len > (size_t)INT_MAX) ? INT_MAX : (int)len;
#ifdef _WIN32
    return recvfrom(sock, (char *)buf, chunk, 0, src, src_len);
#else
    ssize_t n = recvfrom(sock, buf, (size_t)chunk, 0, src, src_len);
    return (n < 0) ? -1 : (int)n;
#endif
}

#endif /* NET_COMPAT_H */
