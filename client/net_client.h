/* Included alongside "raylib.h": never include OS socket headers here. */
#ifndef NET_CLIENT_H
#define NET_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"

typedef struct NetClient NetClient;

typedef enum
{
    NET_STATE_DISCONNECTED = 0,
    NET_STATE_DISCOVERING,
    NET_STATE_CONNECTING,
    NET_STATE_HANDSHAKING,
    NET_STATE_SYNCING,
    NET_STATE_CONNECTED,
    NET_STATE_ERROR
} NetState;

typedef enum
{
    NET_EVENT_NONE = 0,
    NET_EVENT_SERVER_FOUND,
    NET_EVENT_CONNECTED,
    NET_EVENT_SNAPSHOT_RECEIVED,
    NET_EVENT_PIXEL_UPDATE,
    NET_EVENT_PLACE_ACK,
    NET_EVENT_PLACE_REJECT,
    NET_EVENT_DISCONNECTED,
    NET_EVENT_ERROR,
    NET_EVENT_PLAYER_JOINED,
    NET_EVENT_PLAYER_LEFT,
    NET_EVENT_NAME_TAKEN,
    NET_EVENT_ADMIN_RESULT
} NetEventType;

typedef struct
{
    NetEventType type;
    union
    {
        struct
        {
            char server_ip[64];
            uint16_t tcp_port;
        } discovered;
        struct
        {
            uint32_t client_id;
            uint16_t canvas_width;
            uint16_t canvas_height;
            uint32_t cooldown_ms;
        } connected;
        struct
        {
            uint16_t width;
            uint16_t height;
        } snapshot;
        struct
        {
            uint16_t x;
            uint16_t y;
            uint8_t color;
            uint32_t placed_by_client_id;
        } pixel;
        struct
        {
            uint32_t cooldown_ms;
        } ack;
        struct
        {
            uint8_t reason;
            uint32_t remaining_ms;
        } reject;
        ProtoPlayer player;
        ProtoAdminReply admin;
    } data;
} NetEvent;

typedef struct
{
    NetState state;
    uint32_t client_id;

    char server_ip[64];
    uint16_t tcp_port;

    uint16_t canvas_width;
    uint16_t canvas_height;
    const uint8_t *canvas_pixels;
    bool canvas_dirty;
    uint8_t palette_size;

    uint32_t cooldown_duration_ms;
    uint32_t cooldown_remaining_ms;

    char player_name[PROTO_NAME_MAX + 1];
    uint8_t pixels_left;
    uint8_t pixel_budget;
    uint32_t next_pixel_ms;
    uint32_t refill_ms;

    char status_message[128];
    char last_error[128];
} NetClientView;

NetClient *net_client_create(void);
void net_client_destroy(NetClient *nc);

bool net_client_discover(NetClient *nc, uint16_t discovery_port);

bool net_client_connect(NetClient *nc, const char *host, uint16_t port);

void net_client_disconnect(NetClient *nc);

void net_client_poll(NetClient *nc, uint32_t dt_ms);

bool net_client_set_name(NetClient *nc, const char *name);
const char *net_client_player_name(const NetClient *nc, uint32_t client_id);

bool net_client_send_pixel(NetClient *nc, uint16_t x, uint16_t y, uint8_t color);

bool net_client_send_admin(NetClient *nc, const ProtoAdmin *request);

void net_client_set_cursor(NetClient *nc, bool on_canvas, uint16_t x, uint16_t y);

size_t net_client_get_cursors(const NetClient *nc, ProtoCursor *out, size_t out_cap);

const NetClientView *net_client_get_view(const NetClient *nc);

void net_client_clear_dirty(NetClient *nc);

bool net_client_get_pixel(const NetClient *nc, uint16_t x, uint16_t y, uint8_t *out_color);

bool net_client_pop_event(NetClient *nc, NetEvent *out_event);

const char *net_state_str(NetState state);

#endif
