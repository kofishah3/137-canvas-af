#ifdef _WIN32
/* Winsock's select() watches at most 64 sockets unless this is raised before winsock2.h. */
#define FD_SETSIZE 128
#endif

#include "net_server.h"
#include "../common/net_compat.h"
#include "../common/protocol.h"
#include "clock.h"
#include "game.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NET_RX_CAP 4096u
#define NET_MAX_CLIENT_PAYLOAD 64u
#define NET_TX_MAX_CAP (4u * 1024u * 1024u)
#define NET_UDP_MAX_PER_POLL 128
#define NET_LISTEN_BACKLOG 16
#define CURSOR_SEND_INTERVAL_MS 50u
#define CURSOR_RESEND_INTERVAL_MS 1000u

typedef struct
{
    net_socket_t sock;
    char addr[48];
    uint8_t rx[NET_RX_CAP];
    size_t rx_len;
    uint8_t *tx;
    size_t tx_len;
    size_t tx_cap;
    const char *drop_reason;
    struct sockaddr_in cursor_addr;
    bool has_cursor_addr;
} NetConn;

struct NetServer
{
    net_socket_t listen_sock;
    net_socket_t disc_sock;
    uint16_t tcp_port;
    NetConn conns[MAX_CLIENTS];
    Game game;
    int current_slot;
    uint32_t sent_cursor_version;
    uint64_t last_cursor_send_ms;
};

static void log_msg(const char *fmt, ...)
{
    char ts[16];
    time_t now = time(NULL);
    strftime(ts, sizeof(ts), "%H:%M:%S", localtime(&now));
    printf("[%s] ", ts);

    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);

    printf("\n");
    fflush(stdout);
}

static void format_addr(const struct sockaddr_in *addr, char *out, size_t out_cap)
{
    char ip[INET_ADDRSTRLEN] = "?";
    inet_ntop(AF_INET, &addr->sin_addr, ip, sizeof(ip));
    snprintf(out, out_cap, "%s:%u", ip, (unsigned)ntohs(addr->sin_port));
}

static int online_count(const NetServer *ns)
{
    int n = 0;
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (ns->conns[i].sock != NET_INVALID_SOCKET)
        {
            n++;
        }
    }
    return n;
}

static void conn_drop(NetConn *c, const char *reason)
{
    if (c->drop_reason == NULL)
    {
        c->drop_reason = reason;
    }
}

static void log_admin(NetServer *ns, int slot, const ProtoAdminReply *reply)
{
    const ClientState *cl = &ns->game.clients[slot];
    if (reply->result == ADMIN_WRONG_PIN)
    {
        log_msg("%s entered a wrong admin PIN (%u of %u tries)", cl->name,
                (unsigned)cl->wrong_pins, (unsigned)GAME_MAX_WRONG_PINS);
    }
    else if (reply->result == ADMIN_DISABLED)
    {
        log_msg("%s tried the admin settings, but they are off (start with -a PIN)", cl->name);
    }
    else if (reply->result != ADMIN_OK)
    {
        log_msg("%s sent admin settings that are out of range", cl->name);
    }
    else if (reply->action == ADMIN_CHECK_PIN)
    {
        log_msg("%s opened the admin settings", cl->name);
    }
    else if (reply->action == ADMIN_SET_RULES)
    {
        log_msg("%s changed the rules: %u pixel(s), one back every %u ms", cl->name,
                (unsigned)ns->game.pixel_budget, (unsigned)ns->game.cooldown_ms);
    }
    else if (reply->action == ADMIN_CLEAR_CANVAS)
    {
        log_msg("%s cleared the canvas", cl->name);
    }
}

static void log_reply(NetServer *ns, int slot, const uint8_t *data, size_t len)
{
    const uint8_t *payload = data + PROTO_HEADER_SIZE;
    size_t payload_len = len - PROTO_HEADER_SIZE;
    ProtoWelcome w;
    ProtoPixelUpdate u;
    ProtoPlaceReject r;
    ProtoAdminReply a;

    if (data[0] == MSG_WELCOME && proto_decode_welcome(payload, payload_len, &w))
    {
        log_msg("%s joined as %s (#%u)", ns->conns[slot].addr, ns->game.clients[slot].name,
                (unsigned)w.client_id);
    }
    else if (data[0] == MSG_PIXEL_UPDATE && proto_decode_pixel_update(payload, payload_len, &u))
    {
        log_msg("%s placed color %u at (%u, %u)", ns->game.clients[slot].name,
                (unsigned)u.color, (unsigned)u.x, (unsigned)u.y);
    }
    else if (data[0] == MSG_PLACE_REJECT && proto_decode_place_reject(payload, payload_len, &r))
    {
        log_msg("%s rejected: %s", ns->game.clients[slot].name,
                proto_reject_reason_str(r.reason));
    }
    else if (data[0] == MSG_NAME_TAKEN)
    {
        log_msg("%s tried a name that is already playing", ns->conns[slot].addr);
    }
    else if (data[0] == MSG_ADMIN_RESULT && proto_decode_admin_result(payload, payload_len, &a))
    {
        log_admin(ns, slot, &a);
    }
}

/* Called by game.c. Only queues: closing a socket here would break game.c's broadcast loop. */
static void server_send(void *ctx, int slot, const uint8_t *data, size_t len)
{
    NetServer *ns = (NetServer *)ctx;
    NetConn *c = &ns->conns[slot];

    if (c->sock == NET_INVALID_SOCKET || c->drop_reason != NULL || len < PROTO_HEADER_SIZE)
    {
        return;
    }
    if (slot == ns->current_slot)
    {
        log_reply(ns, slot, data, len);
    }
    if (c->tx_len + len > NET_TX_MAX_CAP)
    {
        conn_drop(c, "too slow, send queue full");
        return;
    }
    if (c->tx_len + len > c->tx_cap)
    {
        size_t new_cap = c->tx_cap ? c->tx_cap * 2 : 4096;
        while (new_cap < c->tx_len + len)
        {
            new_cap *= 2;
        }
        uint8_t *grown = realloc(c->tx, new_cap);
        if (grown == NULL)
        {
            conn_drop(c, "out of memory");
            return;
        }
        c->tx = grown;
        c->tx_cap = new_cap;
    }
    memcpy(c->tx + c->tx_len, data, len);
    c->tx_len += len;
}

static void conn_flush(NetConn *c)
{
    size_t sent = 0;
    while (sent < c->tx_len)
    {
        int n = net_send(c->sock, c->tx + sent, c->tx_len - sent);
        if (n > 0)
        {
            sent += (size_t)n;
            continue;
        }
        if (n < 0)
        {
            int err = net_last_error();
            if (net_err_interrupted(err))
            {
                continue;
            }
            if (!net_err_would_block(err))
            {
                conn_drop(c, "connection lost while sending");
            }
        }
        break;
    }
    if (sent > 0)
    {
        memmove(c->tx, c->tx + sent, c->tx_len - sent);
        c->tx_len -= sent;
    }
}

static void process_frames(NetServer *ns, int slot)
{
    NetConn *c = &ns->conns[slot];
    size_t off = 0;

    while (c->drop_reason == NULL && c->rx_len - off >= PROTO_HEADER_SIZE)
    {
        ProtoFrameHeader hdr;
        proto_decode_header(c->rx + off, c->rx_len - off, &hdr);
        if (hdr.payload_len > NET_MAX_CLIENT_PAYLOAD)
        {
            conn_drop(c, "sent an oversized message");
            break;
        }
        size_t frame_len = PROTO_HEADER_SIZE + hdr.payload_len;
        if (c->rx_len - off < frame_len)
        {
            break;
        }

        ns->current_slot = slot;
        bool ok = game_on_message(&ns->game, slot, hdr.type, c->rx + off + PROTO_HEADER_SIZE,
                                  hdr.payload_len, clock_now_ms());
        ns->current_slot = -1;
        if (!ok)
        {
            conn_drop(c, "broke the protocol");
            break;
        }
        off += frame_len;
    }

    if (off > 0)
    {
        memmove(c->rx, c->rx + off, c->rx_len - off);
        c->rx_len -= off;
    }
}

static void conn_read(NetServer *ns, int slot)
{
    NetConn *c = &ns->conns[slot];

    while (c->drop_reason == NULL)
    {
        int n = net_recv(c->sock, c->rx + c->rx_len, NET_RX_CAP - c->rx_len);
        if (n > 0)
        {
            c->rx_len += (size_t)n;
            process_frames(ns, slot);
            continue;
        }
        if (n == 0)
        {
            conn_drop(c, "closed the connection");
            return;
        }
        int err = net_last_error();
        if (net_err_interrupted(err))
        {
            continue;
        }
        if (!net_err_would_block(err))
        {
            conn_drop(c, "connection lost");
        }
        return;
    }
}

static void conn_close(NetServer *ns, int slot)
{
    NetConn *c = &ns->conns[slot];
    bool joined = ns->game.clients[slot].joined;
    char name[PROTO_NAME_MAX + 1];
    snprintf(name, sizeof(name), "%s", ns->game.clients[slot].name);
    const char *reason = c->drop_reason ? c->drop_reason : "server shutting down";

    game_on_disconnect(&ns->game, slot);
    net_close_socket(c->sock);
    free(c->tx);
    c->sock = NET_INVALID_SOCKET;
    c->tx = NULL;
    c->tx_len = 0;
    c->tx_cap = 0;
    c->rx_len = 0;
    c->drop_reason = NULL;
    c->has_cursor_addr = false;

    if (joined)
    {
        log_msg("%s left: %s (%d online)", name, reason, online_count(ns));
    }
    else
    {
        log_msg("%s left before joining: %s (%d online)", c->addr, reason, online_count(ns));
    }
}

static void accept_clients(NetServer *ns)
{
    for (;;)
    {
        struct sockaddr_in addr;
        net_socklen_t addr_len = (net_socklen_t)sizeof(addr);
        net_socket_t cs = accept(ns->listen_sock, (struct sockaddr *)&addr, &addr_len);
        if (cs == NET_INVALID_SOCKET)
        {
            return;
        }

        char who[48];
        format_addr(&addr, who, sizeof(who));

        int slot = -1;
        for (int i = 0; i < MAX_CLIENTS && slot < 0; i++)
        {
            if (ns->conns[i].sock == NET_INVALID_SOCKET)
            {
                slot = i;
            }
        }
#ifndef _WIN32
        if (cs >= FD_SETSIZE)
        {
            slot = -1;
        }
#endif
        if (slot < 0 || net_set_nonblocking(cs, 1) != 0)
        {
            log_msg("%s refused: server is full", who);
            net_close_socket(cs);
            continue;
        }
        net_set_nodelay(cs, 1);
        net_set_nosigpipe(cs);

        NetConn *c = &ns->conns[slot];
        c->sock = cs;
        snprintf(c->addr, sizeof(c->addr), "%s", who);
        game_on_connect(&ns->game, slot, addr.sin_addr.s_addr);
        log_msg("%s connected (%d online)", who, online_count(ns));
    }
}

static void answer_discovery(NetServer *ns, const ProtoDiscoverReq *req,
                             const struct sockaddr_in *from)
{
    if (req->proto_version != PROTO_VERSION)
    {
        return;
    }

    ProtoDiscoverReply reply = {PROTO_VERSION, ns->tcp_port};
    uint8_t out[PROTO_DISCOVER_REPLY_SIZE];
    size_t len = proto_encode_discover_reply(out, sizeof(out), &reply);
    net_sendto(ns->disc_sock, out, len, (const struct sockaddr *)from,
               (net_socklen_t)sizeof(*from));

    char who[48];
    format_addr(from, who, sizeof(who));
    log_msg("discovery request from %s", who);
}

static void receive_cursor(NetServer *ns, const ProtoCursor *cursor,
                           const struct sockaddr_in *from)
{
    int slot = game_on_cursor(&ns->game, cursor, from->sin_addr.s_addr, clock_now_ms());
    if (slot < 0)
    {
        return;
    }
    ns->conns[slot].cursor_addr = *from;
    ns->conns[slot].has_cursor_addr = true;
}

static void read_udp_packets(NetServer *ns)
{
    for (int i = 0; i < NET_UDP_MAX_PER_POLL; i++)
    {
        uint8_t pkt[64];
        struct sockaddr_in from;
        net_socklen_t from_len = (net_socklen_t)sizeof(from);
        int n = net_recvfrom(ns->disc_sock, pkt, sizeof(pkt), (struct sockaddr *)&from, &from_len);
        if (n < 0)
        {
            if (net_err_would_block(net_last_error()))
            {
                return;
            }
            continue;
        }

        ProtoDiscoverReq req;
        ProtoCursor cursor;
        if (proto_decode_discover_req(pkt, (size_t)n, &req))
        {
            answer_discovery(ns, &req, &from);
        }
        else if (proto_decode_cursor_update(pkt, (size_t)n, &cursor))
        {
            receive_cursor(ns, &cursor, &from);
        }
    }
}

static void send_cursors(NetServer *ns)
{
    uint64_t now_ms = clock_now_ms();
    if (ns->disc_sock == NET_INVALID_SOCKET ||
        now_ms < ns->last_cursor_send_ms + CURSOR_SEND_INTERVAL_MS)
    {
        return;
    }

    game_hide_idle_cursors(&ns->game, now_ms);
    bool changed = ns->game.cursor_version != ns->sent_cursor_version;
    bool resend_due = now_ms >= ns->last_cursor_send_ms + CURSOR_RESEND_INTERVAL_MS;
    if (!changed && !resend_due)
    {
        return;
    }

    uint8_t packet[PROTO_CURSOR_BATCH_MAX_SIZE];
    size_t len = game_encode_cursors(&ns->game, packet, sizeof(packet));
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        NetConn *c = &ns->conns[i];
        if (c->sock != NET_INVALID_SOCKET && c->has_cursor_addr)
        {
            net_sendto(ns->disc_sock, packet, len, (const struct sockaddr *)&c->cursor_addr,
                       (net_socklen_t)sizeof(c->cursor_addr));
        }
    }
    ns->sent_cursor_version = ns->game.cursor_version;
    ns->last_cursor_send_ms = now_ms;
}

static net_socket_t open_socket(int type, uint16_t port)
{
    int proto = (type == SOCK_STREAM) ? IPPROTO_TCP : IPPROTO_UDP;
    net_socket_t sock = socket(AF_INET, type, proto);
    if (sock == NET_INVALID_SOCKET)
    {
        return NET_INVALID_SOCKET;
    }
#ifndef _WIN32
    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, (socklen_t)sizeof(yes));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(sock, (struct sockaddr *)&addr, (net_socklen_t)sizeof(addr)) != 0 ||
        (type == SOCK_STREAM && listen(sock, NET_LISTEN_BACKLOG) != 0) ||
        net_set_nonblocking(sock, 1) != 0)
    {
        fprintf(stderr, "could not open %s port %u (error %d), is a server already running?\n",
                type == SOCK_STREAM ? "TCP" : "UDP", (unsigned)port, net_last_error());
        net_close_socket(sock);
        return NET_INVALID_SOCKET;
    }
    return sock;
}

NetServer *net_server_create(uint16_t tcp_port, uint16_t width, uint16_t height,
                             uint32_t cooldown_ms, uint8_t pixel_budget)
{
    if (net_platform_init() != 0)
    {
        return NULL;
    }
    NetServer *ns = calloc(1, sizeof(*ns));
    if (ns == NULL)
    {
        net_platform_cleanup();
        return NULL;
    }
    ns->tcp_port = tcp_port;
    ns->current_slot = -1;
    ns->disc_sock = NET_INVALID_SOCKET;
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        ns->conns[i].sock = NET_INVALID_SOCKET;
    }

    if (!game_init(&ns->game, width, height, cooldown_ms, server_send, ns))
    {
        free(ns);
        net_platform_cleanup();
        return NULL;
    }
    game_set_pixel_budget(&ns->game, pixel_budget);
    ns->listen_sock = open_socket(SOCK_STREAM, tcp_port);
    if (ns->listen_sock == NET_INVALID_SOCKET)
    {
        game_free(&ns->game);
        free(ns);
        net_platform_cleanup();
        return NULL;
    }
    ns->disc_sock = open_socket(SOCK_DGRAM, (uint16_t)PROTO_DEFAULT_DISCOVERY_PORT);
    return ns;
}

void net_server_destroy(NetServer *ns)
{
    if (ns == NULL)
    {
        return;
    }
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (ns->conns[i].sock != NET_INVALID_SOCKET)
        {
            conn_close(ns, i);
        }
    }
    net_close_socket(ns->disc_sock);
    net_close_socket(ns->listen_sock);
    game_free(&ns->game);
    free(ns);
    net_platform_cleanup();
}

bool net_server_poll(NetServer *ns, uint32_t timeout_ms)
{
    fd_set rfds;
    fd_set wfds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);

    net_socket_t max_sock = ns->listen_sock;
    FD_SET(ns->listen_sock, &rfds);
    if (ns->disc_sock != NET_INVALID_SOCKET)
    {
        FD_SET(ns->disc_sock, &rfds);
        if (ns->disc_sock > max_sock)
        {
            max_sock = ns->disc_sock;
        }
    }
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        NetConn *c = &ns->conns[i];
        if (c->sock == NET_INVALID_SOCKET)
        {
            continue;
        }
        FD_SET(c->sock, &rfds);
        if (c->tx_len > 0)
        {
            FD_SET(c->sock, &wfds);
        }
        if (c->sock > max_sock)
        {
            max_sock = c->sock;
        }
    }

    if (timeout_ms > CURSOR_SEND_INTERVAL_MS)
    {
        timeout_ms = CURSOR_SEND_INTERVAL_MS;
    }
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000u);
    tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);
    int rc = select((int)(max_sock + 1), &rfds, &wfds, NULL, &tv);
    if (rc < 0)
    {
        int err = net_last_error();
        if (net_err_interrupted(err))
        {
            return true;
        }
        log_msg("select() failed (error %d)", err);
        return false;
    }

    if (rc > 0)
    {
        for (int i = 0; i < MAX_CLIENTS; i++)
        {
            NetConn *c = &ns->conns[i];
            if (c->sock != NET_INVALID_SOCKET && FD_ISSET(c->sock, &rfds))
            {
                conn_read(ns, i);
            }
        }
        if (FD_ISSET(ns->listen_sock, &rfds))
        {
            accept_clients(ns);
        }
        if (ns->disc_sock != NET_INVALID_SOCKET && FD_ISSET(ns->disc_sock, &rfds))
        {
            read_udp_packets(ns);
        }
    }
    send_cursors(ns);

    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        NetConn *c = &ns->conns[i];
        if (c->sock != NET_INVALID_SOCKET && c->drop_reason == NULL && c->tx_len > 0)
        {
            conn_flush(c);
        }
    }
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (ns->conns[i].sock != NET_INVALID_SOCKET && ns->conns[i].drop_reason != NULL)
        {
            conn_close(ns, i);
        }
    }
    return true;
}

CanvasLoadResult net_server_load_canvas(NetServer *ns, const char *path)
{
    return game_load_canvas(&ns->game, path);
}

bool net_server_save_canvas(NetServer *ns, const char *path)
{
    return game_save_canvas(&ns->game, path);
}

bool net_server_set_admin_pin(NetServer *ns, const char *pin)
{
    return game_set_admin_pin(&ns->game, pin);
}
