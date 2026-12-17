#include "game.h"

#include <stdlib.h>
#include <string.h>

#include "../common/protocol.h"

static bool valid_slot(int slot)
{
    return slot >= 0 && slot < MAX_CLIENTS;
}

static void send_to(Game *g, int slot, const uint8_t *data, size_t len)
{
    if (len > 0 && g->send != NULL)
    {
        g->send(g->net_ctx, slot, data, len);
    }
}

static void broadcast(Game *g, const uint8_t *data, size_t len)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (g->clients[i].in_use && g->clients[i].joined)
        {
            send_to(g, i, data, len);
        }
    }
}

static void send_reject(Game *g, int slot, uint8_t reason, uint32_t remaining_ms)
{
    ProtoPlaceReject rej = {reason, remaining_ms};
    uint8_t buf[PROTO_HEADER_SIZE + PROTO_PLACE_REJECT_PAYLOAD_SIZE];
    send_to(g, slot, buf, proto_encode_place_reject(buf, sizeof(buf), &rej));
}

static IpCooldown *ip_cooldown_entry(Game *g, uint32_t ip)
{
    IpCooldown *soonest = &g->ip_cooldowns[0];
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        IpCooldown *entry = &g->ip_cooldowns[i];
        if (entry->ip == ip)
        {
            return entry;
        }
        if (entry->next_place_ms < soonest->next_place_ms)
        {
            soonest = entry;
        }
    }
    return soonest;
}

static void remember_cooldown(Game *g, uint32_t ip, uint64_t next_place_ms)
{
    IpCooldown *entry = ip_cooldown_entry(g, ip);
    if (next_place_ms > entry->next_place_ms)
    {
        entry->ip = ip;
        entry->next_place_ms = next_place_ms;
    }
}

static uint64_t remembered_cooldown(const Game *g, uint32_t ip)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (g->ip_cooldowns[i].ip == ip)
        {
            return g->ip_cooldowns[i].next_place_ms;
        }
    }
    return 0;
}

static uint32_t assign_client_id(Game *g)
{
    if (g->next_client_id == 0)
    {
        g->next_client_id = 1;
    }
    return g->next_client_id++;
}

static bool handle_hello(Game *g, int slot, const uint8_t *payload, size_t payload_len)
{
    ClientState *cl = &g->clients[slot];
    ProtoHello hello;

    if (cl->joined)
    {
        return false;
    }
    if (!proto_decode_hello(payload, payload_len, &hello) || hello.proto_version != PROTO_VERSION)
    {
        return false;
    }

    ProtoWelcome welcome = {
        .client_id = assign_client_id(g),
        .canvas_width = g->canvas.width,
        .canvas_height = g->canvas.height,
        .cooldown_ms = g->cooldown_ms,
        .palette_size = g->palette_size,
    };
    uint8_t buf[PROTO_HEADER_SIZE + PROTO_WELCOME_PAYLOAD_SIZE];
    size_t welcome_len = proto_encode_welcome(buf, sizeof(buf), &welcome);
    size_t snapshot_len = proto_encode_canvas_snapshot(g->snapshot_buf, g->snapshot_cap,
                                                       g->canvas.width, g->canvas.height,
                                                       g->canvas.pixels);
    if (welcome_len == 0 || snapshot_len == 0)
    {
        return false;
    }

    cl->id = welcome.client_id;
    send_to(g, slot, buf, welcome_len);
    send_to(g, slot, g->snapshot_buf, snapshot_len);
    cl->joined = true;
    return true;
}

static bool handle_place_pixel(Game *g, int slot, const uint8_t *payload, size_t payload_len,
                               uint64_t now_ms)
{
    ClientState *cl = &g->clients[slot];
    ProtoPlacePixel req;

    if (!cl->joined || !proto_decode_place_pixel(payload, payload_len, &req))
    {
        send_reject(g, slot, REJECT_PROTOCOL_ERROR, 0);
        return true;
    }
    if (!canvas_in_bounds(&g->canvas, req.x, req.y))
    {
        send_reject(g, slot, REJECT_OUT_OF_BOUNDS, 0);
        return true;
    }
    if (req.color >= g->palette_size)
    {
        send_reject(g, slot, REJECT_INVALID_COLOR, 0);
        return true;
    }
    if (now_ms < cl->next_place_ms)
    {
        send_reject(g, slot, REJECT_COOLDOWN, (uint32_t)(cl->next_place_ms - now_ms));
        return true;
    }

    canvas_set(&g->canvas, req.x, req.y, req.color);
    g->unsaved_changes = true;
    cl->next_place_ms = now_ms + g->cooldown_ms;

    ProtoPlaceAck ack = {g->cooldown_ms};
    uint8_t ack_buf[PROTO_HEADER_SIZE + PROTO_PLACE_ACK_PAYLOAD_SIZE];
    send_to(g, slot, ack_buf, proto_encode_place_ack(ack_buf, sizeof(ack_buf), &ack));

    ProtoPixelUpdate upd = {req.x, req.y, req.color, cl->id};
    uint8_t upd_buf[PROTO_HEADER_SIZE + PROTO_PIXEL_UPDATE_PAYLOAD_SIZE];
    broadcast(g, upd_buf, proto_encode_pixel_update(upd_buf, sizeof(upd_buf), &upd));
    return true;
}

bool game_init(Game *g, uint16_t width, uint16_t height, uint32_t cooldown_ms,
               SendFn send, void *net_ctx)
{
    if (g == NULL)
    {
        return false;
    }
    memset(g, 0, sizeof(*g));

    size_t pixel_count = (size_t)width * (size_t)height;
    if (pixel_count > (size_t)PROTO_MAX_PAYLOAD_SIZE - PROTO_SNAPSHOT_HEADER_SIZE)
    {
        return false;
    }
    if (!canvas_init(&g->canvas, width, height))
    {
        return false;
    }

    g->snapshot_cap = PROTO_HEADER_SIZE + PROTO_SNAPSHOT_HEADER_SIZE + pixel_count;
    g->snapshot_buf = malloc(g->snapshot_cap);
    if (g->snapshot_buf == NULL)
    {
        canvas_free(&g->canvas);
        return false;
    }

    g->next_client_id = 1;
    g->cooldown_ms = cooldown_ms;
    g->palette_size = (uint8_t)PROTO_PALETTE_MAX;
    g->send = send;
    g->net_ctx = net_ctx;
    return true;
}

void game_free(Game *g)
{
    if (g == NULL)
    {
        return;
    }
    free(g->snapshot_buf);
    canvas_free(&g->canvas);
    memset(g, 0, sizeof(*g));
}

void game_on_connect(Game *g, int slot, uint32_t ip)
{
    if (g == NULL || !valid_slot(slot))
    {
        return;
    }
    ClientState *cl = &g->clients[slot];
    memset(cl, 0, sizeof(*cl));
    cl->in_use = true;
    cl->ip = ip;
    cl->next_place_ms = remembered_cooldown(g, ip);
}

void game_on_disconnect(Game *g, int slot)
{
    if (g == NULL || !valid_slot(slot))
    {
        return;
    }
    ClientState *cl = &g->clients[slot];
    if (cl->in_use)
    {
        remember_cooldown(g, cl->ip, cl->next_place_ms);
    }
    if (cl->cursor_visible)
    {
        g->cursor_version++;
    }
    memset(cl, 0, sizeof(*cl));
}

bool game_on_message(Game *g, int slot, uint8_t type,
                     const uint8_t *payload, size_t payload_len, uint64_t now_ms)
{
    if (g == NULL || !valid_slot(slot) || !g->clients[slot].in_use)
    {
        return false;
    }

    switch (type)
    {
    case MSG_HELLO:
        return handle_hello(g, slot, payload, payload_len);
    case MSG_PLACE_PIXEL:
        return handle_place_pixel(g, slot, payload, payload_len, now_ms);
    default:
        return false;
    }
}

CanvasLoadResult game_load_canvas(Game *g, const char *path)
{
    return canvas_load(&g->canvas, path, g->palette_size);
}

bool game_save_canvas(Game *g, const char *path)
{
    if (!g->unsaved_changes)
    {
        return true;
    }
    if (!canvas_save(&g->canvas, path))
    {
        return false;
    }
    g->unsaved_changes = false;
    return true;
}

static int slot_of_client(const Game *g, uint32_t client_id)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (g->clients[i].joined && g->clients[i].id == client_id)
        {
            return i;
        }
    }
    return -1;
}

static void hide_cursor(Game *g, ClientState *cl)
{
    if (cl->cursor_visible)
    {
        cl->cursor_visible = false;
        g->cursor_version++;
    }
}

int game_on_cursor(Game *g, const ProtoCursor *cursor, uint32_t ip, uint64_t now_ms)
{
    int slot = slot_of_client(g, cursor->client_id);
    if (slot < 0 || g->clients[slot].ip != ip)
    {
        return -1;
    }

    ClientState *cl = &g->clients[slot];
    if (cursor->x == PROTO_CURSOR_HIDDEN || cursor->y == PROTO_CURSOR_HIDDEN)
    {
        hide_cursor(g, cl);
        return slot;
    }
    if (!canvas_in_bounds(&g->canvas, cursor->x, cursor->y))
    {
        return -1;
    }

    bool moved = !cl->cursor_visible || cl->cursor_x != cursor->x || cl->cursor_y != cursor->y;
    cl->cursor_visible = true;
    cl->cursor_x = cursor->x;
    cl->cursor_y = cursor->y;
    cl->cursor_seen_ms = now_ms;
    if (moved)
    {
        g->cursor_version++;
    }
    return slot;
}

void game_hide_idle_cursors(Game *g, uint64_t now_ms)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        ClientState *cl = &g->clients[i];
        if (cl->cursor_visible && now_ms - cl->cursor_seen_ms >= GAME_CURSOR_TIMEOUT_MS)
        {
            hide_cursor(g, cl);
        }
    }
}

size_t game_encode_cursors(const Game *g, uint8_t *dst, size_t dst_cap)
{
    ProtoCursor cursors[MAX_CLIENTS];
    size_t count = 0;
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        const ClientState *cl = &g->clients[i];
        if (cl->cursor_visible)
        {
            cursors[count].client_id = cl->id;
            cursors[count].x = cl->cursor_x;
            cursors[count].y = cl->cursor_y;
            count++;
        }
    }
    return proto_encode_cursor_batch(dst, dst_cap, cursors, count);
}
