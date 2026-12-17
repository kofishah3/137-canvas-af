#include "net_client.h"
#include "../common/net_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NET_RX_INITIAL_CAP 8192u
#define NET_TX_INITIAL_CAP 1024u
#define NET_TX_MAX_CAP (256u * 1024u)
#define NET_READ_CHUNK_SIZE 4096u
#define NET_RX_MAX_CAP ((size_t)PROTO_HEADER_SIZE + (size_t)PROTO_MAX_PAYLOAD_SIZE + (size_t)NET_READ_CHUNK_SIZE)
#define NET_MAX_BYTES_PER_POLL (256u * 1024u)
#define NET_EVENT_QUEUE_CAP 256u
#define NET_CONNECT_TIMEOUT_MS 5000u
#define NET_HANDSHAKE_TIMEOUT_MS 5000u
#define NET_DISCOVER_INTERVAL_MS 500u
#define NET_DISCOVER_TIMEOUT_MS 10000u
#define NET_CURSOR_PORT PROTO_DEFAULT_DISCOVERY_PORT
#define NET_CURSOR_MOVE_INTERVAL_MS 50u
#define NET_CURSOR_KEEPALIVE_INTERVAL_MS 1000u
#define NET_CURSOR_STALE_MS 3000u
#define NET_CURSOR_MAX_READS_PER_POLL 64

static int g_platform_refcount = 0;

struct NetClient
{
    net_socket_t sock;

    net_socket_t disc_sock;
    uint16_t disc_port;
    uint32_t disc_probe_elapsed_ms;

    net_socket_t cursor_sock;
    struct sockaddr_in cursor_server_addr;
    uint16_t cursor_x;
    uint16_t cursor_y;
    uint16_t sent_cursor_x;
    uint16_t sent_cursor_y;
    bool cursor_first_send_pending;
    uint32_t ms_since_cursor_send;
    uint32_t ms_since_cursor_batch;
    ProtoCursor other_cursors[PROTO_CURSOR_BATCH_MAX];
    size_t other_cursor_count;

    ProtoPlayer players[PROTO_CURSOR_BATCH_MAX];
    size_t player_count;

    uint8_t *canvas_buf;
    size_t canvas_buf_cap;

    uint8_t *rx_buf;
    size_t rx_len;
    size_t rx_cap;

    uint8_t *tx_buf;
    size_t tx_len;
    size_t tx_cap;

    uint32_t state_elapsed_ms;

    NetEvent events[NET_EVENT_QUEUE_CAP];
    size_t ev_head;
    size_t ev_tail;
    size_t ev_count;

    NetClientView view;
};

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0)
    {
        return;
    }
    if (src == NULL)
    {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dst_size, "%s", src);
}

static void push_event(NetClient *nc, const NetEvent *ev)
{
    if (nc->ev_count == NET_EVENT_QUEUE_CAP)
    {
        if (ev->type == NET_EVENT_PIXEL_UPDATE)
        {
            return;
        }
        bool evicted = false;
        for (size_t i = 0; i < nc->ev_count; i++)
        {
            size_t idx = (nc->ev_head + i) % NET_EVENT_QUEUE_CAP;
            if (nc->events[idx].type == NET_EVENT_PIXEL_UPDATE)
            {
                for (size_t j = i; j + 1u < nc->ev_count; j++)
                {
                    size_t dst = (nc->ev_head + j) % NET_EVENT_QUEUE_CAP;
                    size_t src = (nc->ev_head + j + 1u) % NET_EVENT_QUEUE_CAP;
                    nc->events[dst] = nc->events[src];
                }
                nc->ev_tail = (nc->ev_tail + NET_EVENT_QUEUE_CAP - 1u) % NET_EVENT_QUEUE_CAP;
                nc->ev_count--;
                evicted = true;
                break;
            }
        }
        if (!evicted)
        {
            nc->ev_head = (nc->ev_head + 1u) % NET_EVENT_QUEUE_CAP;
            nc->ev_count--;
        }
    }
    nc->events[nc->ev_tail] = *ev;
    nc->ev_tail = (nc->ev_tail + 1u) % NET_EVENT_QUEUE_CAP;
    nc->ev_count++;
}

static void close_transport(NetClient *nc)
{
    if (nc->sock != NET_INVALID_SOCKET)
    {
        net_close_socket(nc->sock);
        nc->sock = NET_INVALID_SOCKET;
    }
    if (nc->disc_sock != NET_INVALID_SOCKET)
    {
        net_close_socket(nc->disc_sock);
        nc->disc_sock = NET_INVALID_SOCKET;
    }
    if (nc->cursor_sock != NET_INVALID_SOCKET)
    {
        net_close_socket(nc->cursor_sock);
        nc->cursor_sock = NET_INVALID_SOCKET;
    }
    nc->cursor_first_send_pending = false;
    nc->other_cursor_count = 0;
    nc->player_count = 0;
    nc->view.pixel_budget = 0;
    nc->view.pixels_left = 0;
    nc->view.next_pixel_ms = 0;
    nc->disc_port = 0;
    nc->disc_probe_elapsed_ms = 0;
    nc->rx_len = 0;
    nc->tx_len = 0;
    nc->state_elapsed_ms = 0;
}

static void fail_connection(NetClient *nc, const char *reason, bool is_disconnect)
{
    close_transport(nc);
    nc->view.state = is_disconnect ? NET_STATE_DISCONNECTED : NET_STATE_ERROR;
    copy_str(nc->view.status_message, sizeof(nc->view.status_message), reason);
    if (!is_disconnect)
    {
        copy_str(nc->view.last_error, sizeof(nc->view.last_error), reason);
    }

    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = is_disconnect ? NET_EVENT_DISCONNECTED : NET_EVENT_ERROR;
    push_event(nc, &ev);
}

static bool ensure_rx_capacity(NetClient *nc, size_t min_cap)
{
    if (min_cap <= nc->rx_cap)
    {
        return true;
    }
    size_t max_cap = NET_RX_MAX_CAP;
    if (min_cap > max_cap)
    {
        return false;
    }
    size_t new_cap = (nc->rx_cap > 0) ? nc->rx_cap : NET_RX_INITIAL_CAP;
    while (new_cap < min_cap)
    {
        if (new_cap > max_cap / 2u)
        {
            new_cap = max_cap;
            break;
        }
        new_cap *= 2u;
    }
    uint8_t *grown = (uint8_t *)realloc(nc->rx_buf, new_cap);
    if (grown == NULL)
    {
        return false;
    }
    nc->rx_buf = grown;
    nc->rx_cap = new_cap;
    return true;
}

static bool ensure_tx_capacity(NetClient *nc, size_t min_cap)
{
    if (min_cap <= nc->tx_cap)
    {
        return true;
    }
    if (min_cap > NET_TX_MAX_CAP)
    {
        return false;
    }
    size_t new_cap = (nc->tx_cap > 0) ? nc->tx_cap : NET_TX_INITIAL_CAP;
    while (new_cap < min_cap)
    {
        if (new_cap > NET_TX_MAX_CAP / 2u)
        {
            new_cap = NET_TX_MAX_CAP;
            break;
        }
        new_cap *= 2u;
    }
    uint8_t *grown = (uint8_t *)realloc(nc->tx_buf, new_cap);
    if (grown == NULL)
    {
        return false;
    }
    nc->tx_buf = grown;
    nc->tx_cap = new_cap;
    return true;
}

static bool flush_tx(NetClient *nc)
{
    while (nc->tx_len > 0 && nc->sock != NET_INVALID_SOCKET)
    {
        int sent = net_send(nc->sock, nc->tx_buf, nc->tx_len);
        if (sent > 0)
        {
            size_t n = (size_t)sent;
            if (n < nc->tx_len)
            {
                memmove(nc->tx_buf, nc->tx_buf + n, nc->tx_len - n);
            }
            nc->tx_len -= n;
        }
        else if (sent == 0)
        {
            return true;
        }
        else
        {
            int err = net_last_error();
            if (net_err_would_block(err))
            {
                return true;
            }
            if (net_err_interrupted(err))
            {
                continue;
            }
            char msg[128];
            snprintf(msg, sizeof(msg), "Send failed (socket error %d)", err);
            fail_connection(nc, msg, false);
            return false;
        }
    }
    return true;
}

static bool enqueue_tx(NetClient *nc, const uint8_t *data, size_t len)
{
    if (len == 0)
    {
        return true;
    }
    if (!ensure_tx_capacity(nc, nc->tx_len + len))
    {
        return false;
    }
    memcpy(nc->tx_buf + nc->tx_len, data, len);
    nc->tx_len += len;
    return flush_tx(nc);
}

static bool start_handshake(NetClient *nc)
{
    ProtoHello hello = {.proto_version = (uint8_t)PROTO_VERSION};
    copy_str(hello.name, sizeof(hello.name), nc->view.player_name);

    uint8_t frame[PROTO_HEADER_SIZE + PROTO_HELLO_MAX_PAYLOAD_SIZE];
    size_t n = proto_encode_hello(frame, sizeof(frame), &hello);
    if (n == 0)
    {
        fail_connection(nc, "Failed to encode handshake message", false);
        return false;
    }

    nc->view.state = NET_STATE_HANDSHAKING;
    nc->state_elapsed_ms = 0;
    copy_str(nc->view.status_message, sizeof(nc->view.status_message), "Handshaking with server...");

    if (!enqueue_tx(nc, frame, n))
    {
        if (nc->view.state != NET_STATE_ERROR)
        {
            fail_connection(nc, "Failed to queue handshake", false);
        }
        return false;
    }
    return true;
}

static void open_cursor_socket(NetClient *nc)
{
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons((uint16_t)NET_CURSOR_PORT);
    if (inet_pton(AF_INET, nc->view.server_ip, &server_addr.sin_addr) != 1)
    {
        return;
    }

    net_socket_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == NET_INVALID_SOCKET)
    {
        return;
    }

    struct sockaddr_in local;
    memset(&local, 0, sizeof(local));
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = 0;

    if (net_set_nonblocking(sock, 1) != 0 ||
        bind(sock, (const struct sockaddr *)&local, (net_socklen_t)sizeof(local)) != 0)
    {
        net_close_socket(sock);
        return;
    }

    nc->cursor_sock = sock;
    nc->cursor_server_addr = server_addr;
    nc->cursor_first_send_pending = true;
    nc->ms_since_cursor_send = 0;
    nc->ms_since_cursor_batch = 0;
    nc->other_cursor_count = 0;
}

static bool handle_welcome(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    if (nc->view.state != NET_STATE_HANDSHAKING)
    {
        fail_connection(nc, "Unexpected MSG_WELCOME from server", false);
        return false;
    }

    ProtoWelcome w;
    if (!proto_decode_welcome(payload, payload_len, &w))
    {
        fail_connection(nc, "Malformed MSG_WELCOME from server", false);
        return false;
    }
    if (w.canvas_width == 0 || w.canvas_height == 0)
    {
        fail_connection(nc, "Server reported invalid canvas dimensions", false);
        return false;
    }

    /* Canvas size is published by the snapshot handler, after canvas_buf is resized. */
    nc->view.client_id = w.client_id;
    nc->view.cooldown_duration_ms = w.cooldown_ms;
    nc->view.cooldown_remaining_ms = 0;
    nc->view.palette_size = (w.palette_size > 0 && w.palette_size <= PROTO_PALETTE_MAX)
                                ? w.palette_size
                                : (uint8_t)PROTO_PALETTE_MAX;

    nc->view.state = NET_STATE_SYNCING;
    nc->state_elapsed_ms = 0;
    snprintf(nc->view.status_message, sizeof(nc->view.status_message),
             "Connected as client #%u, loading canvas...", w.client_id);

    open_cursor_socket(nc);

    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NET_EVENT_CONNECTED;
    ev.data.connected.client_id = w.client_id;
    ev.data.connected.canvas_width = w.canvas_width;
    ev.data.connected.canvas_height = w.canvas_height;
    ev.data.connected.cooldown_ms = w.cooldown_ms;
    push_event(nc, &ev);
    return true;
}

static bool handle_canvas_snapshot(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    if (nc->view.state != NET_STATE_SYNCING && nc->view.state != NET_STATE_CONNECTED)
    {
        fail_connection(nc, "Received canvas snapshot before handshake completed", false);
        return false;
    }

    ProtoSnapshotHeader hdr;
    const uint8_t *pixels = NULL;
    if (!proto_decode_snapshot_header(payload, payload_len, &hdr, &pixels))
    {
        fail_connection(nc, "Malformed MSG_CANVAS_SNAPSHOT from server", false);
        return false;
    }

    size_t pixel_count = (size_t)hdr.width * (size_t)hdr.height;
    if (pixel_count > nc->canvas_buf_cap)
    {
        uint8_t *new_buf = (uint8_t *)realloc(nc->canvas_buf, pixel_count);
        if (new_buf == NULL)
        {
            fail_connection(nc, "Out of memory allocating canvas buffer", false);
            return false;
        }
        nc->canvas_buf = new_buf;
        nc->canvas_buf_cap = pixel_count;
    }

    memcpy(nc->canvas_buf, pixels, pixel_count);
    uint8_t max_color = (nc->view.palette_size > 0 && nc->view.palette_size <= PROTO_PALETTE_MAX)
                            ? nc->view.palette_size
                            : (uint8_t)PROTO_PALETTE_MAX;
    for (size_t i = 0; i < pixel_count; i++)
    {
        if (nc->canvas_buf[i] >= max_color)
        {
            nc->canvas_buf[i] = 0;
        }
    }
    nc->view.canvas_width = hdr.width;
    nc->view.canvas_height = hdr.height;
    nc->view.canvas_pixels = nc->canvas_buf;
    nc->view.canvas_dirty = true;
    nc->view.state = NET_STATE_CONNECTED;
    nc->state_elapsed_ms = 0;

    snprintf(nc->view.status_message, sizeof(nc->view.status_message),
             "Connected (ID #%u) - %ux%u canvas",
             nc->view.client_id, (unsigned)hdr.width, (unsigned)hdr.height);

    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NET_EVENT_SNAPSHOT_RECEIVED;
    ev.data.snapshot.width = hdr.width;
    ev.data.snapshot.height = hdr.height;
    push_event(nc, &ev);
    return true;
}

static bool handle_pixel_update(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    if (nc->view.state != NET_STATE_CONNECTED || nc->canvas_buf == NULL)
    {
        return true;
    }

    ProtoPixelUpdate upd;
    if (!proto_decode_pixel_update(payload, payload_len, &upd))
    {
        fail_connection(nc, "Malformed MSG_PIXEL_UPDATE from server", false);
        return false;
    }
    if (upd.x >= nc->view.canvas_width || upd.y >= nc->view.canvas_height)
    {
        return true;
    }
    if (upd.color >= nc->view.palette_size || upd.color >= PROTO_PALETTE_MAX)
    {
        return true;
    }

    size_t idx = (size_t)upd.y * (size_t)nc->view.canvas_width + (size_t)upd.x;
    nc->canvas_buf[idx] = upd.color;
    nc->view.canvas_dirty = true;

    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NET_EVENT_PIXEL_UPDATE;
    ev.data.pixel.x = upd.x;
    ev.data.pixel.y = upd.y;
    ev.data.pixel.color = upd.color;
    ev.data.pixel.placed_by_client_id = upd.placed_by_client_id;
    push_event(nc, &ev);
    return true;
}

static bool handle_place_ack(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    if (nc->view.state != NET_STATE_CONNECTED)
    {
        return true;
    }

    ProtoPlaceAck ack;
    if (!proto_decode_place_ack(payload, payload_len, &ack))
    {
        fail_connection(nc, "Malformed MSG_PLACE_ACK from server", false);
        return false;
    }

    nc->view.cooldown_remaining_ms = ack.cooldown_ms;
    if (ack.cooldown_ms > 0)
    {
        snprintf(nc->view.status_message, sizeof(nc->view.status_message),
                 "Pixel placed (cooldown %.1fs)", (double)ack.cooldown_ms / 1000.0);
    }
    else
    {
        copy_str(nc->view.status_message, sizeof(nc->view.status_message), "Pixel placed");
    }

    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NET_EVENT_PLACE_ACK;
    ev.data.ack.cooldown_ms = ack.cooldown_ms;
    push_event(nc, &ev);
    return true;
}

static bool handle_place_reject(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    if (nc->view.state != NET_STATE_CONNECTED)
    {
        return true;
    }

    ProtoPlaceReject rej;
    if (!proto_decode_place_reject(payload, payload_len, &rej))
    {
        fail_connection(nc, "Malformed MSG_PLACE_REJECT from server", false);
        return false;
    }

    if (rej.reason == (uint8_t)REJECT_COOLDOWN)
    {
        nc->view.cooldown_remaining_ms = rej.remaining_ms;
        snprintf(nc->view.status_message, sizeof(nc->view.status_message),
                 "Cooldown active (%.1fs left)", (double)rej.remaining_ms / 1000.0);
    }
    else
    {
        snprintf(nc->view.status_message, sizeof(nc->view.status_message),
                 "Placement rejected: %s", proto_reject_reason_str(rej.reason));
    }

    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NET_EVENT_PLACE_REJECT;
    ev.data.reject.reason = rej.reason;
    ev.data.reject.remaining_ms = rej.remaining_ms;
    push_event(nc, &ev);
    return true;
}

static bool handle_budget(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    ProtoBudget budget;
    if (!proto_decode_budget(payload, payload_len, &budget))
    {
        fail_connection(nc, "Malformed MSG_BUDGET from server", false);
        return false;
    }
    nc->view.pixels_left = budget.pixels_left;
    nc->view.pixel_budget = budget.pixel_budget;
    nc->view.next_pixel_ms = budget.next_pixel_ms;
    nc->view.refill_ms = budget.refill_ms;
    return true;
}

static ProtoPlayer *find_player(NetClient *nc, uint32_t client_id)
{
    for (size_t i = 0; i < nc->player_count; i++)
    {
        if (nc->players[i].client_id == client_id)
        {
            return &nc->players[i];
        }
    }
    return NULL;
}

static bool handle_player_joined(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    ProtoPlayer player;
    if (!proto_decode_player_joined(payload, payload_len, &player))
    {
        fail_connection(nc, "Malformed MSG_PLAYER_JOINED from server", false);
        return false;
    }

    ProtoPlayer *known = find_player(nc, player.client_id);
    if (known != NULL)
    {
        *known = player;
    }
    else if (nc->player_count < PROTO_CURSOR_BATCH_MAX)
    {
        nc->players[nc->player_count++] = player;
    }

    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NET_EVENT_PLAYER_JOINED;
    ev.data.player = player;
    push_event(nc, &ev);
    return true;
}

static bool handle_player_left(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    uint32_t client_id = 0;
    if (!proto_decode_player_left(payload, payload_len, &client_id))
    {
        fail_connection(nc, "Malformed MSG_PLAYER_LEFT from server", false);
        return false;
    }

    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NET_EVENT_PLAYER_LEFT;
    ev.data.player.client_id = client_id;

    ProtoPlayer *known = find_player(nc, client_id);
    if (known != NULL)
    {
        ev.data.player = *known;
        *known = nc->players[nc->player_count - 1];
        nc->player_count--;
    }
    push_event(nc, &ev);
    return true;
}

static bool handle_name_taken(NetClient *nc)
{
    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NET_EVENT_NAME_TAKEN;
    push_event(nc, &ev);
    fail_connection(nc, "That name is already playing", false);
    return false;
}

static bool handle_admin_result(NetClient *nc, const uint8_t *payload, size_t payload_len)
{
    NetEvent ev;
    memset(&ev, 0, sizeof(ev));
    if (!proto_decode_admin_result(payload, payload_len, &ev.data.admin))
    {
        fail_connection(nc, "Malformed MSG_ADMIN_RESULT from server", false);
        return false;
    }
    ev.type = NET_EVENT_ADMIN_RESULT;
    push_event(nc, &ev);
    return true;
}

static bool dispatch_frame(NetClient *nc, uint8_t type, const uint8_t *payload, size_t payload_len)
{
    switch ((ProtoMsgType)type)
    {
    case MSG_WELCOME:
        return handle_welcome(nc, payload, payload_len);
    case MSG_CANVAS_SNAPSHOT:
        return handle_canvas_snapshot(nc, payload, payload_len);
    case MSG_PIXEL_UPDATE:
        return handle_pixel_update(nc, payload, payload_len);
    case MSG_PLACE_ACK:
        return handle_place_ack(nc, payload, payload_len);
    case MSG_PLACE_REJECT:
        return handle_place_reject(nc, payload, payload_len);
    case MSG_BUDGET:
        return handle_budget(nc, payload, payload_len);
    case MSG_PLAYER_JOINED:
        return handle_player_joined(nc, payload, payload_len);
    case MSG_PLAYER_LEFT:
        return handle_player_left(nc, payload, payload_len);
    case MSG_NAME_TAKEN:
        return handle_name_taken(nc);
    case MSG_ADMIN_RESULT:
        return handle_admin_result(nc, payload, payload_len);
    default:
        return true;
    }
}

static void send_cursor_update(NetClient *nc)
{
    ProtoCursor update;
    update.client_id = nc->view.client_id;
    update.x = nc->cursor_x;
    update.y = nc->cursor_y;

    uint8_t packet[PROTO_CURSOR_UPDATE_SIZE];
    size_t n = proto_encode_cursor_update(packet, sizeof(packet), &update);
    if (n == 0)
    {
        return;
    }

    (void)net_sendto(nc->cursor_sock, packet, n, (const struct sockaddr *)&nc->cursor_server_addr,
                     (net_socklen_t)sizeof(nc->cursor_server_addr));
    nc->sent_cursor_x = nc->cursor_x;
    nc->sent_cursor_y = nc->cursor_y;
    nc->cursor_first_send_pending = false;
    nc->ms_since_cursor_send = 0;
}

static bool is_from_cursor_server(const NetClient *nc, const struct sockaddr_in *from)
{
    return from->sin_addr.s_addr == nc->cursor_server_addr.sin_addr.s_addr &&
           from->sin_port == nc->cursor_server_addr.sin_port;
}

static void store_cursor_batch(NetClient *nc, const ProtoCursor *cursors, size_t count)
{
    nc->other_cursor_count = 0;
    for (size_t i = 0; i < count; i++)
    {
        if (cursors[i].client_id != nc->view.client_id)
        {
            nc->other_cursors[nc->other_cursor_count++] = cursors[i];
        }
    }
    nc->ms_since_cursor_batch = 0;
}

static void receive_cursor_batches(NetClient *nc)
{
    for (int reads = 0; reads < NET_CURSOR_MAX_READS_PER_POLL; reads++)
    {
        uint8_t packet[PROTO_CURSOR_BATCH_MAX_SIZE];
        struct sockaddr_in from;
        memset(&from, 0, sizeof(from));
        net_socklen_t from_len = (net_socklen_t)sizeof(from);

        int n = net_recvfrom(nc->cursor_sock, packet, sizeof(packet),
                             (struct sockaddr *)&from, &from_len);
        if (n > 0)
        {
            ProtoCursor cursors[PROTO_CURSOR_BATCH_MAX];
            size_t count = 0;
            if (is_from_cursor_server(nc, &from) &&
                proto_decode_cursor_batch(packet, (size_t)n, cursors, PROTO_CURSOR_BATCH_MAX, &count))
            {
                store_cursor_batch(nc, cursors, count);
            }
        }
        else if (n == 0)
        {
            break;
        }
        else
        {
            int err = net_last_error();
            if (net_err_interrupted(err))
            {
                continue;
            }
#ifdef _WIN32
            if (err == WSAECONNRESET)
            {
                continue;
            }
#endif
            break;
        }
    }
}

static void poll_cursors(NetClient *nc, uint32_t dt_ms)
{
    if (nc->cursor_sock == NET_INVALID_SOCKET)
    {
        return;
    }

    receive_cursor_batches(nc);

    nc->ms_since_cursor_batch += dt_ms;
    if (nc->ms_since_cursor_batch >= NET_CURSOR_STALE_MS)
    {
        nc->other_cursor_count = 0;
    }

    nc->ms_since_cursor_send += dt_ms;
    bool moved = nc->cursor_x != nc->sent_cursor_x || nc->cursor_y != nc->sent_cursor_y;
    bool move_due = moved && nc->ms_since_cursor_send >= NET_CURSOR_MOVE_INTERVAL_MS;
    bool keepalive_due = nc->ms_since_cursor_send >= NET_CURSOR_KEEPALIVE_INTERVAL_MS;
    if (nc->cursor_first_send_pending || move_due || keepalive_due)
    {
        send_cursor_update(nc);
    }
}

static void send_discovery_probes(NetClient *nc)
{
    if (nc->disc_sock == NET_INVALID_SOCKET || nc->disc_port == 0)
    {
        return;
    }

    ProtoDiscoverReq req;
    req.proto_version = (uint8_t)PROTO_VERSION;

    uint8_t pkt[PROTO_DISCOVER_REQ_SIZE];
    size_t n = proto_encode_discover_req(pkt, sizeof(pkt), &req);
    if (n == 0)
    {
        return;
    }

    /* Also probe loopback so single-machine testing works without a LAN route. */
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(nc->disc_port);

    dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    (void)net_sendto(nc->disc_sock, pkt, n, (const struct sockaddr *)&dst, (net_socklen_t)sizeof(dst));

    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    (void)net_sendto(nc->disc_sock, pkt, n, (const struct sockaddr *)&dst, (net_socklen_t)sizeof(dst));
}

static void poll_discovering(NetClient *nc, uint32_t dt_ms)
{
    if (nc->disc_sock == NET_INVALID_SOCKET)
    {
        return;
    }

    nc->state_elapsed_ms += dt_ms;
    nc->disc_probe_elapsed_ms += dt_ms;

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(nc->disc_sock, &rfds);

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 0;

    int nfds = 0;
#ifndef _WIN32
    nfds = nc->disc_sock + 1;
#endif

    int ready = select(nfds, &rfds, NULL, NULL, &tv);
    if (ready > 0 && FD_ISSET(nc->disc_sock, &rfds))
    {
        for (int reads = 0; reads < 64; reads++)
        {
            uint8_t buf[64];
            struct sockaddr_in from;
            memset(&from, 0, sizeof(from));
            net_socklen_t from_len = (net_socklen_t)sizeof(from);

            int n = net_recvfrom(nc->disc_sock, buf, sizeof(buf),
                                 (struct sockaddr *)&from, &from_len);
            if (n > 0)
            {
                ProtoDiscoverReply reply;
                if (proto_decode_discover_reply(buf, (size_t)n, &reply) &&
                    reply.proto_version == (uint8_t)PROTO_VERSION)
                {
                    char ip[64];
                    if (inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip)) != NULL)
                    {
                        NetEvent ev;
                        memset(&ev, 0, sizeof(ev));
                        ev.type = NET_EVENT_SERVER_FOUND;
                        copy_str(ev.data.discovered.server_ip,
                                 sizeof(ev.data.discovered.server_ip), ip);
                        ev.data.discovered.tcp_port = reply.tcp_port;
                        push_event(nc, &ev);

                        close_transport(nc);
                        (void)net_client_connect(nc, ip, reply.tcp_port);
                        return;
                    }
                }
            }
            else if (n == 0)
            {
                break;
            }
            else
            {
                int err = net_last_error();
                if (net_err_would_block(err))
                {
                    break;
                }
                if (net_err_interrupted(err))
                {
                    continue;
                }
#ifdef _WIN32
                // Ignore ICMP Port Unreachable from localhost probes before server starts
                if (err == WSAECONNRESET)
                {
                    continue;
                }
#endif
                break;
            }
        }
    }

    if (nc->state_elapsed_ms >= NET_DISCOVER_TIMEOUT_MS)
    {
        fail_connection(nc, "No server found on network (timed out)", false);
        return;
    }

    if (nc->disc_probe_elapsed_ms >= NET_DISCOVER_INTERVAL_MS)
    {
        nc->disc_probe_elapsed_ms = 0;
        send_discovery_probes(nc);
    }
}

static void poll_connecting(NetClient *nc, uint32_t dt_ms)
{
    nc->state_elapsed_ms += dt_ms;

    fd_set wfds;
    fd_set efds;
    FD_ZERO(&wfds);
    FD_ZERO(&efds);
    FD_SET(nc->sock, &wfds);
    FD_SET(nc->sock, &efds);

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 0;

    int nfds = 0;
#ifndef _WIN32
    nfds = nc->sock + 1;
#endif

    int ready = select(nfds, NULL, &wfds, &efds, &tv);
    if (ready < 0)
    {
        int err = net_last_error();
        if (net_err_interrupted(err))
        {
            return;
        }
        char msg[128];
        snprintf(msg, sizeof(msg), "select() failed while connecting (error %d)", err);
        fail_connection(nc, msg, false);
        return;
    }

    if (ready == 0)
    {
        if (nc->state_elapsed_ms >= NET_CONNECT_TIMEOUT_MS)
        {
            fail_connection(nc, "Connection timed out", false);
        }
        return;
    }

    int so_err = 0;
    if (net_get_socket_error(nc->sock, &so_err) != 0)
    {
        fail_connection(nc, "Failed to verify TCP connection status", false);
        return;
    }

    if (FD_ISSET(nc->sock, &efds) || so_err != 0)
    {
        char msg[128];
        snprintf(msg, sizeof(msg), "Unable to connect to %s:%u (error %d)",
                 nc->view.server_ip, (unsigned)nc->view.tcp_port, so_err);
        fail_connection(nc, msg, false);
        return;
    }

    if (FD_ISSET(nc->sock, &wfds))
    {
        (void)start_handshake(nc);
    }
}

static void poll_read_and_parse(NetClient *nc)
{
    size_t total_read = 0;

    while (nc->sock != NET_INVALID_SOCKET && total_read < NET_MAX_BYTES_PER_POLL)
    {
        size_t space = (nc->rx_len < NET_RX_MAX_CAP) ? (NET_RX_MAX_CAP - nc->rx_len) : 0u;
        if (space == 0u)
        {
            break;
        }

        size_t chunk = (space < NET_READ_CHUNK_SIZE) ? space : NET_READ_CHUNK_SIZE;
        size_t poll_rem = NET_MAX_BYTES_PER_POLL - total_read;
        if (chunk > poll_rem)
        {
            chunk = poll_rem;
        }

        if (!ensure_rx_capacity(nc, nc->rx_len + chunk))
        {
            fail_connection(nc, "Receive buffer limit exceeded", false);
            return;
        }

        int n = net_recv(nc->sock, nc->rx_buf + nc->rx_len, chunk);
        if (n > 0)
        {
            nc->rx_len += (size_t)n;
            total_read += (size_t)n;
        }
        else if (n == 0)
        {
            fail_connection(nc, "Server closed the connection", true);
            return;
        }
        else
        {
            int err = net_last_error();
            if (net_err_would_block(err))
            {
                break;
            }
            if (net_err_interrupted(err))
            {
                continue;
            }
            char msg[128];
            snprintf(msg, sizeof(msg), "Connection lost (socket error %d)", err);
            fail_connection(nc, msg, false);
            return;
        }
    }

    size_t offset = 0;
    while (nc->rx_len - offset >= PROTO_HEADER_SIZE)
    {
        ProtoFrameHeader hdr;
        proto_decode_header(nc->rx_buf + offset, nc->rx_len - offset, &hdr);

        if (hdr.payload_len > PROTO_MAX_PAYLOAD_SIZE)
        {
            fail_connection(nc, "Server sent frame exceeding maximum payload size", false);
            return;
        }

        size_t frame_size = (size_t)PROTO_HEADER_SIZE + (size_t)hdr.payload_len;
        if (nc->rx_len - offset < frame_size)
        {
            if (!ensure_rx_capacity(nc, frame_size))
            {
                fail_connection(nc, "Out of memory growing receive buffer", false);
                return;
            }
            break;
        }

        if (!dispatch_frame(nc, hdr.type, nc->rx_buf + offset + PROTO_HEADER_SIZE, hdr.payload_len))
        {
            return;
        }
        offset += frame_size;
    }

    if (offset > 0)
    {
        size_t remaining = nc->rx_len - offset;
        if (remaining > 0)
        {
            memmove(nc->rx_buf, nc->rx_buf + offset, remaining);
        }
        nc->rx_len = remaining;
    }
}

NetClient *net_client_create(void)
{
    if (g_platform_refcount == 0)
    {
        if (net_platform_init() != 0)
        {
            return NULL;
        }
    }
    g_platform_refcount++;

    NetClient *nc = (NetClient *)calloc(1u, sizeof(NetClient));
    if (nc == NULL)
    {
        g_platform_refcount--;
        if (g_platform_refcount == 0)
        {
            net_platform_cleanup();
        }
        return NULL;
    }

    nc->sock = NET_INVALID_SOCKET;
    nc->disc_sock = NET_INVALID_SOCKET;
    nc->cursor_sock = NET_INVALID_SOCKET;
    nc->cursor_x = PROTO_CURSOR_HIDDEN;
    nc->cursor_y = PROTO_CURSOR_HIDDEN;
    nc->view.state = NET_STATE_DISCONNECTED;
    nc->view.palette_size = (uint8_t)PROTO_PALETTE_MAX;
    copy_str(nc->view.status_message, sizeof(nc->view.status_message), "Disconnected");
    return nc;
}

void net_client_destroy(NetClient *nc)
{
    if (nc == NULL)
    {
        return;
    }
    close_transport(nc);
    free(nc->canvas_buf);
    free(nc->rx_buf);
    free(nc->tx_buf);
    free(nc);

    g_platform_refcount--;
    if (g_platform_refcount <= 0)
    {
        g_platform_refcount = 0;
        net_platform_cleanup();
    }
}

bool net_client_discover(NetClient *nc, uint16_t discovery_port)
{
    if (nc == NULL)
    {
        return false;
    }

    uint16_t target_port = (discovery_port == 0)
                               ? (uint16_t)PROTO_DEFAULT_DISCOVERY_PORT
                               : discovery_port;

    bool had_active_tcp = (nc->sock != NET_INVALID_SOCKET);
    close_transport(nc);
    if (had_active_tcp)
    {
        NetEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = NET_EVENT_DISCONNECTED;
        push_event(nc, &ev);
    }

    nc->view.client_id = 0;
    nc->view.server_ip[0] = '\0';
    nc->view.tcp_port = 0;
    nc->view.canvas_width = 0;
    nc->view.canvas_height = 0;
    nc->view.canvas_pixels = NULL;
    nc->view.canvas_dirty = false;
    nc->view.cooldown_remaining_ms = 0;
    nc->view.last_error[0] = '\0';

    net_socket_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == NET_INVALID_SOCKET)
    {
        fail_connection(nc, "Failed to create UDP discovery socket", false);
        return false;
    }

    if (net_set_nonblocking(sock, 1) != 0)
    {
        net_close_socket(sock);
        fail_connection(nc, "Failed to set non-blocking mode on discovery socket", false);
        return false;
    }

    if (net_set_broadcast(sock, 1) != 0)
    {
        net_close_socket(sock);
        fail_connection(nc, "Failed to enable UDP broadcast on discovery socket", false);
        return false;
    }

    struct sockaddr_in local;
    memset(&local, 0, sizeof(local));
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = 0;

    if (bind(sock, (const struct sockaddr *)&local, (net_socklen_t)sizeof(local)) != 0)
    {
        net_close_socket(sock);
        fail_connection(nc, "Failed to bind UDP discovery socket", false);
        return false;
    }

    nc->disc_sock = sock;
    nc->disc_port = target_port;
    nc->disc_probe_elapsed_ms = 0;
    nc->state_elapsed_ms = 0;
    nc->view.state = NET_STATE_DISCOVERING;
    snprintf(nc->view.status_message, sizeof(nc->view.status_message),
             "Searching for server on UDP port %u...", (unsigned)target_port);

    send_discovery_probes(nc);
    return true;
}

bool net_client_connect(NetClient *nc, const char *host, uint16_t port)
{
    if (nc == NULL || host == NULL || host[0] == '\0' || port == 0)
    {
        return false;
    }

    bool had_active = (nc->sock != NET_INVALID_SOCKET);
    close_transport(nc);
    if (had_active)
    {
        NetEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = NET_EVENT_DISCONNECTED;
        push_event(nc, &ev);
    }

    nc->view.client_id = 0;
    nc->view.canvas_width = 0;
    nc->view.canvas_height = 0;
    nc->view.canvas_pixels = NULL;
    nc->view.canvas_dirty = false;
    nc->view.cooldown_remaining_ms = 0;
    nc->view.last_error[0] = '\0';

    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);

    int gai = getaddrinfo(host, port_str, &hints, &res);
    if (gai != 0 || res == NULL)
    {
        char msg[128];
        snprintf(msg, sizeof(msg), "Could not resolve host '%s'", host);
        fail_connection(nc, msg, false);
        return false;
    }

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    if (res->ai_addrlen >= sizeof(sin))
    {
        memcpy(&sin, res->ai_addr, sizeof(sin));
    }
    if (inet_ntop(AF_INET, &sin.sin_addr, nc->view.server_ip,
                  sizeof(nc->view.server_ip)) == NULL)
    {
        copy_str(nc->view.server_ip, sizeof(nc->view.server_ip), host);
    }
    nc->view.tcp_port = port;

    net_socket_t sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock == NET_INVALID_SOCKET)
    {
        freeaddrinfo(res);
        fail_connection(nc, "Failed to create TCP socket", false);
        return false;
    }

    if (net_set_nonblocking(sock, 1) != 0)
    {
        net_close_socket(sock);
        freeaddrinfo(res);
        fail_connection(nc, "Failed to enable non-blocking socket mode", false);
        return false;
    }

    (void)net_set_nodelay(sock, 1);
    (void)net_set_nosigpipe(sock);

    int rc = connect(sock, res->ai_addr, (net_socklen_t)res->ai_addrlen);
    freeaddrinfo(res);

    if (rc == 0)
    {
        nc->sock = sock;
        return start_handshake(nc);
    }

    int err = net_last_error();
    if (!net_err_in_progress(err))
    {
        net_close_socket(sock);
        char msg[128];
        snprintf(msg, sizeof(msg), "Connect failed to %s:%u (error %d)",
                 nc->view.server_ip, (unsigned)port, err);
        fail_connection(nc, msg, false);
        return false;
    }

    nc->sock = sock;
    nc->view.state = NET_STATE_CONNECTING;
    nc->state_elapsed_ms = 0;
    snprintf(nc->view.status_message, sizeof(nc->view.status_message),
             "Connecting to %s:%u...", nc->view.server_ip, (unsigned)port);
    return true;
}

void net_client_disconnect(NetClient *nc)
{
    if (nc == NULL)
    {
        return;
    }
    bool was_active = (nc->sock != NET_INVALID_SOCKET);
    close_transport(nc);
    nc->view.state = NET_STATE_DISCONNECTED;
    nc->view.cooldown_remaining_ms = 0;
    nc->view.last_error[0] = '\0';
    copy_str(nc->view.status_message, sizeof(nc->view.status_message), "Disconnected");

    if (was_active)
    {
        NetEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = NET_EVENT_DISCONNECTED;
        push_event(nc, &ev);
    }
}

static void refill_budget(NetClientView *view, uint32_t dt_ms)
{
    while (view->next_pixel_ms > 0)
    {
        if (dt_ms < view->next_pixel_ms)
        {
            view->next_pixel_ms -= dt_ms;
            return;
        }
        dt_ms -= view->next_pixel_ms;
        if (view->pixels_left < view->pixel_budget)
        {
            view->pixels_left++;
        }
        view->next_pixel_ms = view->pixels_left < view->pixel_budget ? view->refill_ms : 0;
    }
}

void net_client_poll(NetClient *nc, uint32_t dt_ms)
{
    if (nc == NULL)
    {
        return;
    }

    refill_budget(&nc->view, dt_ms);

    if (nc->view.cooldown_remaining_ms > 0)
    {
        if (dt_ms >= nc->view.cooldown_remaining_ms)
        {
            nc->view.cooldown_remaining_ms = 0;
        }
        else
        {
            nc->view.cooldown_remaining_ms -= dt_ms;
        }
    }

    if (nc->view.state == NET_STATE_DISCOVERING)
    {
        poll_discovering(nc, dt_ms);
        return;
    }

    if (nc->sock == NET_INVALID_SOCKET)
    {
        return;
    }

    if (nc->view.state == NET_STATE_CONNECTING)
    {
        poll_connecting(nc, dt_ms);
        return;
    }

    if (nc->view.state == NET_STATE_HANDSHAKING || nc->view.state == NET_STATE_SYNCING)
    {
        nc->state_elapsed_ms += dt_ms;
        if (nc->state_elapsed_ms >= NET_HANDSHAKE_TIMEOUT_MS)
        {
            fail_connection(nc, "Handshake/sync with server timed out", false);
            return;
        }
    }

    if (nc->tx_len > 0)
    {
        if (!flush_tx(nc))
        {
            return;
        }
    }

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(nc->sock, &rfds);

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 0;

    int nfds = 0;
#ifndef _WIN32
    nfds = nc->sock + 1;
#endif

    int ready = select(nfds, &rfds, NULL, NULL, &tv);
    if (ready < 0)
    {
        int err = net_last_error();
        if (!net_err_interrupted(err))
        {
            char msg[128];
            snprintf(msg, sizeof(msg), "select() failed while polling (error %d)", err);
            fail_connection(nc, msg, false);
        }
        return;
    }

    if (ready > 0 && FD_ISSET(nc->sock, &rfds))
    {
        poll_read_and_parse(nc);
    }

    poll_cursors(nc, dt_ms);
}

bool net_client_send_pixel(NetClient *nc, uint16_t x, uint16_t y, uint8_t color)
{
    if (nc == NULL || nc->view.state != NET_STATE_CONNECTED)
    {
        return false;
    }
    if (x >= nc->view.canvas_width || y >= nc->view.canvas_height)
    {
        copy_str(nc->view.status_message, sizeof(nc->view.status_message),
                 "Coordinates out of bounds");
        return false;
    }
    if (color >= nc->view.palette_size)
    {
        copy_str(nc->view.status_message, sizeof(nc->view.status_message),
                 "Invalid color selected");
        return false;
    }
    if (nc->view.pixel_budget > 0 && nc->view.pixels_left == 0)
    {
        snprintf(nc->view.status_message, sizeof(nc->view.status_message),
                 "Out of pixels, next one in %.1f s", (double)nc->view.next_pixel_ms / 1000.0);
        return false;
    }

    ProtoPlacePixel req;
    req.x = x;
    req.y = y;
    req.color = color;

    uint8_t frame[PROTO_HEADER_SIZE + PROTO_PLACE_PIXEL_PAYLOAD_SIZE];
    size_t n = proto_encode_place_pixel(frame, sizeof(frame), &req);
    if (n == 0 || !enqueue_tx(nc, frame, n))
    {
        return false;
    }

    if (nc->view.pixel_budget > 0)
    {
        nc->view.pixels_left--;
        if (nc->view.next_pixel_ms == 0)
        {
            nc->view.next_pixel_ms = nc->view.refill_ms;
        }
    }
    return true;
}

bool net_client_send_admin(NetClient *nc, const ProtoAdmin *request)
{
    if (nc == NULL || nc->view.state != NET_STATE_CONNECTED)
    {
        return false;
    }
    uint8_t frame[PROTO_HEADER_SIZE + PROTO_ADMIN_MAX_PAYLOAD_SIZE];
    size_t n = proto_encode_admin(frame, sizeof(frame), request);
    return n > 0 && enqueue_tx(nc, frame, n);
}

bool net_client_set_name(NetClient *nc, const char *name)
{
    if (nc == NULL || !proto_name_is_valid(name))
    {
        return false;
    }
    copy_str(nc->view.player_name, sizeof(nc->view.player_name), name);
    return true;
}

const char *net_client_player_name(const NetClient *nc, uint32_t client_id)
{
    if (nc == NULL)
    {
        return NULL;
    }
    for (size_t i = 0; i < nc->player_count; i++)
    {
        if (nc->players[i].client_id == client_id)
        {
            return nc->players[i].name;
        }
    }
    return NULL;
}

void net_client_set_cursor(NetClient *nc, bool on_canvas, uint16_t x, uint16_t y)
{
    if (nc == NULL)
    {
        return;
    }
    if (!on_canvas || x >= nc->view.canvas_width || y >= nc->view.canvas_height)
    {
        nc->cursor_x = PROTO_CURSOR_HIDDEN;
        nc->cursor_y = PROTO_CURSOR_HIDDEN;
        return;
    }
    nc->cursor_x = x;
    nc->cursor_y = y;
}

size_t net_client_get_cursors(const NetClient *nc, ProtoCursor *out, size_t out_cap)
{
    if (nc == NULL || out == NULL)
    {
        return 0;
    }
    size_t count = (nc->other_cursor_count < out_cap) ? nc->other_cursor_count : out_cap;
    memcpy(out, nc->other_cursors, count * sizeof(ProtoCursor));
    return count;
}

const NetClientView *net_client_get_view(const NetClient *nc)
{
    if (nc == NULL)
    {
        return NULL;
    }
    return &nc->view;
}

void net_client_clear_dirty(NetClient *nc)
{
    if (nc == NULL)
    {
        return;
    }
    nc->view.canvas_dirty = false;
}

bool net_client_get_pixel(const NetClient *nc, uint16_t x, uint16_t y, uint8_t *out_color)
{
    if (nc == NULL || out_color == NULL || nc->view.canvas_pixels == NULL || nc->canvas_buf == NULL)
    {
        return false;
    }
    if (x >= nc->view.canvas_width || y >= nc->view.canvas_height)
    {
        return false;
    }
    size_t idx = (size_t)y * (size_t)nc->view.canvas_width + (size_t)x;
    if (idx >= nc->canvas_buf_cap)
    {
        return false;
    }
    *out_color = nc->canvas_buf[idx];
    return true;
}

bool net_client_pop_event(NetClient *nc, NetEvent *out_event)
{
    if (nc == NULL || out_event == NULL || nc->ev_count == 0)
    {
        return false;
    }
    *out_event = nc->events[nc->ev_head];
    nc->ev_head = (nc->ev_head + 1u) % NET_EVENT_QUEUE_CAP;
    nc->ev_count--;
    return true;
}

const char *net_state_str(NetState state)
{
    switch (state)
    {
    case NET_STATE_DISCONNECTED:
        return "Disconnected";
    case NET_STATE_DISCOVERING:
        return "Searching for Server";
    case NET_STATE_CONNECTING:
        return "Connecting";
    case NET_STATE_HANDSHAKING:
        return "Handshaking";
    case NET_STATE_SYNCING:
        return "Loading Canvas";
    case NET_STATE_CONNECTED:
        return "Connected";
    case NET_STATE_ERROR:
        return "Error";
    default:
        return "Unknown";
    }
}
