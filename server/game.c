#include "game.h"

#include <ctype.h>
#include <stdio.h>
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

static bool names_match(const char *a, const char *b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++)
    {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
        {
            return false;
        }
    }
    return *a == *b;
}

static bool is_same_player(const RememberedBudget *entry, const ClientState *cl)
{
    if (cl->chose_name)
    {
        return names_match(entry->name, cl->name);
    }
    return entry->name[0] == '\0' && entry->ip == cl->ip;
}

static RememberedBudget *budget_entry_for(Game *g, const ClientState *cl)
{
    RememberedBudget *soonest = &g->remembered_budgets[0];
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        RememberedBudget *entry = &g->remembered_budgets[i];
        if (is_same_player(entry, cl))
        {
            return entry;
        }
        if (entry->budget_full_ms < soonest->budget_full_ms)
        {
            soonest = entry;
        }
    }
    return soonest;
}

static void remember_budget(Game *g, const ClientState *cl)
{
    RememberedBudget *entry = budget_entry_for(g, cl);
    if (cl->budget_full_ms > entry->budget_full_ms)
    {
        snprintf(entry->name, sizeof(entry->name), "%s", cl->chose_name ? cl->name : "");
        entry->ip = cl->ip;
        entry->budget_full_ms = cl->budget_full_ms;
    }
}

static uint64_t remembered_budget(const Game *g, const ClientState *cl)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (is_same_player(&g->remembered_budgets[i], cl))
        {
            return g->remembered_budgets[i].budget_full_ms;
        }
    }
    return 0;
}

static bool name_in_use(const Game *g, const char *name)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (g->clients[i].joined && names_match(g->clients[i].name, name))
        {
            return true;
        }
    }
    return false;
}

static void send_player_joined(Game *g, int to_slot, const ClientState *player)
{
    ProtoPlayer msg = {.client_id = player->id};
    snprintf(msg.name, sizeof(msg.name), "%s", player->name);
    uint8_t buf[PROTO_HEADER_SIZE + PROTO_PLAYER_JOINED_MAX_PAYLOAD_SIZE];
    size_t len = proto_encode_player_joined(buf, sizeof(buf), &msg);
    if (to_slot >= 0)
    {
        send_to(g, to_slot, buf, len);
    }
    else
    {
        broadcast(g, buf, len);
    }
}

static void send_player_list(Game *g, int to_slot)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        if (g->clients[i].joined)
        {
            send_player_joined(g, to_slot, &g->clients[i]);
        }
    }
}

static uint64_t ms_until_budget_full(const ClientState *cl, uint64_t now_ms)
{
    return cl->budget_full_ms > now_ms ? cl->budget_full_ms - now_ms : 0;
}

static uint64_t pixels_missing(const Game *g, const ClientState *cl, uint64_t now_ms)
{
    uint64_t wait = ms_until_budget_full(cl, now_ms);
    if (g->cooldown_ms == 0)
    {
        return 0;
    }
    return (wait + g->cooldown_ms - 1) / g->cooldown_ms;
}

uint8_t game_pixels_left(const Game *g, int slot, uint64_t now_ms)
{
    uint64_t missing = pixels_missing(g, &g->clients[slot], now_ms);
    return missing >= g->pixel_budget ? 0 : (uint8_t)(g->pixel_budget - missing);
}

uint32_t game_next_pixel_ms(const Game *g, int slot, uint64_t now_ms)
{
    const ClientState *cl = &g->clients[slot];
    uint64_t missing = pixels_missing(g, cl, now_ms);
    if (missing == 0)
    {
        return 0;
    }
    uint64_t missing_after_next = (missing > g->pixel_budget ? g->pixel_budget : missing) - 1;
    return (uint32_t)(ms_until_budget_full(cl, now_ms) - missing_after_next * g->cooldown_ms);
}

static void send_budget(Game *g, int slot, uint64_t now_ms)
{
    ProtoBudget budget = {
        .pixels_left = game_pixels_left(g, slot, now_ms),
        .pixel_budget = g->pixel_budget,
        .next_pixel_ms = game_next_pixel_ms(g, slot, now_ms),
        .refill_ms = g->cooldown_ms,
    };
    uint8_t buf[PROTO_HEADER_SIZE + PROTO_BUDGET_PAYLOAD_SIZE];
    send_to(g, slot, buf, proto_encode_budget(buf, sizeof(buf), &budget));
}

static uint32_t assign_client_id(Game *g)
{
    if (g->next_client_id == 0)
    {
        g->next_client_id = 1;
    }
    return g->next_client_id++;
}

static bool handle_hello(Game *g, int slot, const uint8_t *payload, size_t payload_len,
                         uint64_t now_ms)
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
    if (hello.name[0] != '\0' && name_in_use(g, hello.name))
    {
        uint8_t taken[PROTO_HEADER_SIZE];
        send_to(g, slot, taken, proto_encode_name_taken(taken, sizeof(taken)));
        return true;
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
    cl->chose_name = hello.name[0] != '\0';
    if (cl->chose_name)
    {
        snprintf(cl->name, sizeof(cl->name), "%s", hello.name);
    }
    else
    {
        snprintf(cl->name, sizeof(cl->name), "Player %u", (unsigned)cl->id);
    }
    cl->budget_full_ms = remembered_budget(g, cl);

    send_to(g, slot, buf, welcome_len);
    send_to(g, slot, g->snapshot_buf, snapshot_len);
    send_budget(g, slot, now_ms);
    send_player_list(g, slot);
    cl->joined = true;
    send_player_joined(g, -1, cl);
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
    if (game_pixels_left(g, slot, now_ms) == 0)
    {
        send_reject(g, slot, REJECT_COOLDOWN, game_next_pixel_ms(g, slot, now_ms));
        send_budget(g, slot, now_ms);
        return true;
    }

    canvas_set(&g->canvas, req.x, req.y, req.color);
    g->unsaved_changes = true;
    uint64_t budget_start_ms = cl->budget_full_ms > now_ms ? cl->budget_full_ms : now_ms;
    cl->budget_full_ms = budget_start_ms + g->cooldown_ms;

    bool budget_empty = game_pixels_left(g, slot, now_ms) == 0;
    ProtoPlaceAck ack = {budget_empty ? game_next_pixel_ms(g, slot, now_ms) : 0};
    uint8_t ack_buf[PROTO_HEADER_SIZE + PROTO_PLACE_ACK_PAYLOAD_SIZE];
    send_to(g, slot, ack_buf, proto_encode_place_ack(ack_buf, sizeof(ack_buf), &ack));
    send_budget(g, slot, now_ms);

    ProtoPixelUpdate upd = {req.x, req.y, req.color, cl->id};
    uint8_t upd_buf[PROTO_HEADER_SIZE + PROTO_PIXEL_UPDATE_PAYLOAD_SIZE];
    broadcast(g, upd_buf, proto_encode_pixel_update(upd_buf, sizeof(upd_buf), &upd));
    return true;
}

static void send_admin_result(Game *g, int slot, uint8_t action, uint8_t result)
{
    ProtoAdminReply reply = {action, result};
    uint8_t buf[PROTO_HEADER_SIZE + PROTO_ADMIN_RESULT_PAYLOAD_SIZE];
    send_to(g, slot, buf, proto_encode_admin_result(buf, sizeof(buf), &reply));
}

static void apply_rules(Game *g, uint8_t pixel_budget, uint32_t refill_ms, uint64_t now_ms)
{
    g->pixel_budget = pixel_budget;
    g->cooldown_ms = refill_ms;
    memset(g->remembered_budgets, 0, sizeof(g->remembered_budgets));
    for (int i = 0; i < MAX_CLIENTS; i++)
    {
        g->clients[i].budget_full_ms = 0;
        if (g->clients[i].joined)
        {
            send_budget(g, i, now_ms);
        }
    }
}

static void clear_canvas(Game *g)
{
    canvas_clear(&g->canvas);
    g->unsaved_changes = true;
    size_t len = proto_encode_canvas_snapshot(g->snapshot_buf, g->snapshot_cap, g->canvas.width,
                                              g->canvas.height, g->canvas.pixels);
    broadcast(g, g->snapshot_buf, len);
}

static bool handle_admin(Game *g, int slot, const uint8_t *payload, size_t payload_len,
                         uint64_t now_ms)
{
    ClientState *cl = &g->clients[slot];
    ProtoAdmin req;

    if (!cl->joined || !proto_decode_admin(payload, payload_len, &req))
    {
        return false;
    }
    if (g->admin_pin[0] == '\0')
    {
        send_admin_result(g, slot, req.action, ADMIN_DISABLED);
        return true;
    }
    if (strcmp(req.pin, g->admin_pin) != 0)
    {
        cl->wrong_pins++;
        send_admin_result(g, slot, req.action, ADMIN_WRONG_PIN);
        return cl->wrong_pins < GAME_MAX_WRONG_PINS;
    }
    cl->wrong_pins = 0;

    if (req.action == ADMIN_SET_RULES)
    {
        if (req.pixel_budget == 0 || req.refill_ms > PROTO_MAX_REFILL_MS)
        {
            send_admin_result(g, slot, req.action, ADMIN_BAD_RULES);
            return true;
        }
        apply_rules(g, req.pixel_budget, req.refill_ms, now_ms);
    }
    else if (req.action == ADMIN_CLEAR_CANVAS)
    {
        clear_canvas(g);
    }
    send_admin_result(g, slot, req.action, ADMIN_OK);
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
    g->pixel_budget = (uint8_t)GAME_DEFAULT_PIXEL_BUDGET;
    g->palette_size = (uint8_t)PROTO_PALETTE_MAX;
    g->send = send;
    g->net_ctx = net_ctx;
    return true;
}

void game_set_pixel_budget(Game *g, uint8_t pixel_budget)
{
    g->pixel_budget = pixel_budget > 0 ? pixel_budget : 1;
}

bool game_set_admin_pin(Game *g, const char *pin)
{
    if (!proto_pin_is_valid(pin))
    {
        return false;
    }
    snprintf(g->admin_pin, sizeof(g->admin_pin), "%s", pin);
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
}

void game_on_disconnect(Game *g, int slot)
{
    if (g == NULL || !valid_slot(slot))
    {
        return;
    }
    ClientState *cl = &g->clients[slot];
    if (cl->joined)
    {
        remember_budget(g, cl);
        cl->joined = false;
        uint8_t buf[PROTO_HEADER_SIZE + PROTO_PLAYER_LEFT_PAYLOAD_SIZE];
        broadcast(g, buf, proto_encode_player_left(buf, sizeof(buf), cl->id));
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
        return handle_hello(g, slot, payload, payload_len, now_ms);
    case MSG_PLACE_PIXEL:
        return handle_place_pixel(g, slot, payload, payload_len, now_ms);
    case MSG_ADMIN:
        return handle_admin(g, slot, payload, payload_len, now_ms);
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
