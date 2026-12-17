#ifndef GAME_H
#define GAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../common/protocol.h"
#include "canvas.h"

#define MAX_CLIENTS 64
#define GAME_DEFAULT_WIDTH 256u
#define GAME_DEFAULT_HEIGHT 256u
#define GAME_DEFAULT_COOLDOWN_MS 5000u
#define GAME_DEFAULT_PIXEL_BUDGET 1u
#define GAME_CURSOR_TIMEOUT_MS 3000u
#define GAME_MAX_WRONG_PINS 5u

typedef void (*SendFn)(void *net_ctx, int slot, const uint8_t *data, size_t len);

typedef struct
{
    bool in_use;
    bool joined;
    uint32_t id;
    uint32_t ip;
    char name[PROTO_NAME_MAX + 1];
    bool chose_name;
    uint8_t wrong_pins;
    uint64_t budget_full_ms;
    bool cursor_visible;
    uint16_t cursor_x;
    uint16_t cursor_y;
    uint64_t cursor_seen_ms;
} ClientState;

typedef struct
{
    char name[PROTO_NAME_MAX + 1];
    uint32_t ip;
    uint64_t budget_full_ms;
} RememberedBudget;

typedef struct
{
    Canvas canvas;
    ClientState clients[MAX_CLIENTS];
    RememberedBudget remembered_budgets[MAX_CLIENTS];
    uint32_t next_client_id;
    uint32_t cooldown_ms;
    uint8_t pixel_budget;
    uint8_t palette_size;
    char admin_pin[PROTO_PIN_MAX + 1];
    bool unsaved_changes;
    uint32_t cursor_version;
    uint8_t *snapshot_buf;
    size_t snapshot_cap;
    SendFn send;
    void *net_ctx;
} Game;

bool game_init(Game *g, uint16_t width, uint16_t height, uint32_t cooldown_ms,
               SendFn send, void *net_ctx);
void game_free(Game *g);
void game_set_pixel_budget(Game *g, uint8_t pixel_budget);
bool game_set_admin_pin(Game *g, const char *pin);
uint8_t game_pixels_left(const Game *g, int slot, uint64_t now_ms);
uint32_t game_next_pixel_ms(const Game *g, int slot, uint64_t now_ms);
void game_on_connect(Game *g, int slot, uint32_t ip);
void game_on_disconnect(Game *g, int slot);
bool game_on_message(Game *g, int slot, uint8_t type,
                     const uint8_t *payload, size_t payload_len, uint64_t now_ms);
CanvasLoadResult game_load_canvas(Game *g, const char *path);
bool game_save_canvas(Game *g, const char *path);
int game_on_cursor(Game *g, const ProtoCursor *cursor, uint32_t ip, uint64_t now_ms);
void game_hide_idle_cursors(Game *g, uint64_t now_ms);
size_t game_encode_cursors(const Game *g, uint8_t *dst, size_t dst_cap);

#endif
