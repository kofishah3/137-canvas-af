#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PROTO_VERSION 1u
#define PROTO_DEFAULT_TCP_PORT 7777u
#define PROTO_DEFAULT_DISCOVERY_PORT 7779u
#define PROTO_HEADER_SIZE 5u
#define PROTO_MAX_PAYLOAD_SIZE (1024u * 1024u)
#define PROTO_PALETTE_MAX 16u

#define PROTO_DISCOVERY_MAGIC_0 'C'
#define PROTO_DISCOVERY_MAGIC_1 'N'
#define PROTO_DISCOVERY_MAGIC_2 'V'
#define PROTO_DISCOVERY_MAGIC_3 'S'
#define PROTO_DISCOVER_REQ_SIZE 6u
#define PROTO_DISCOVER_REPLY_SIZE 8u

#define PROTO_HELLO_PAYLOAD_SIZE 1u
#define PROTO_NAME_MAX 16u
#define PROTO_HELLO_MAX_PAYLOAD_SIZE (2u + PROTO_NAME_MAX)
#define PROTO_PLAYER_JOINED_MAX_PAYLOAD_SIZE (5u + PROTO_NAME_MAX)
#define PROTO_PLAYER_LEFT_PAYLOAD_SIZE 4u
#define PROTO_PLACE_PIXEL_PAYLOAD_SIZE 5u
#define PROTO_WELCOME_PAYLOAD_SIZE 13u
#define PROTO_SNAPSHOT_HEADER_SIZE 4u
#define PROTO_PIXEL_UPDATE_PAYLOAD_SIZE 9u
#define PROTO_PLACE_ACK_PAYLOAD_SIZE 4u
#define PROTO_PLACE_REJECT_PAYLOAD_SIZE 5u
#define PROTO_BUDGET_PAYLOAD_SIZE 10u
#define PROTO_PIN_MIN 4u
#define PROTO_PIN_MAX 8u
#define PROTO_ADMIN_MAX_PAYLOAD_SIZE (7u + PROTO_PIN_MAX)
#define PROTO_ADMIN_RESULT_PAYLOAD_SIZE 2u
#define PROTO_MAX_REFILL_MS 600000u

typedef struct
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
} ProtoColor;

extern const ProtoColor PROTO_DEFAULT_PALETTE[PROTO_PALETTE_MAX];

typedef enum
{
    MSG_HELLO = 0x01,
    MSG_PLACE_PIXEL = 0x02,
    MSG_ADMIN = 0x03,

    MSG_WELCOME = 0x81,
    MSG_CANVAS_SNAPSHOT = 0x82,
    MSG_PIXEL_UPDATE = 0x83,
    MSG_PLACE_ACK = 0x84,
    MSG_PLACE_REJECT = 0x85,
    MSG_BUDGET = 0x86,
    MSG_PLAYER_JOINED = 0x87,
    MSG_PLAYER_LEFT = 0x88,
    MSG_NAME_TAKEN = 0x89,
    MSG_ADMIN_RESULT = 0x8A
} ProtoMsgType;

typedef enum
{
    ADMIN_CHECK_PIN = 0,
    ADMIN_SET_RULES = 1,
    ADMIN_CLEAR_CANVAS = 2
} ProtoAdminAction;

typedef enum
{
    ADMIN_OK = 0,
    ADMIN_WRONG_PIN = 1,
    ADMIN_DISABLED = 2,
    ADMIN_BAD_RULES = 3
} ProtoAdminResult;

typedef enum
{
    REJECT_NONE = 0,
    REJECT_COOLDOWN = 1,
    REJECT_OUT_OF_BOUNDS = 2,
    REJECT_INVALID_COLOR = 3,
    REJECT_PROTOCOL_ERROR = 4
} ProtoRejectReason;

typedef struct
{
    uint8_t type;
    uint32_t payload_len;
} ProtoFrameHeader;

typedef struct
{
    uint8_t proto_version;
    char name[PROTO_NAME_MAX + 1];
} ProtoHello;

typedef struct
{
    uint32_t client_id;
    char name[PROTO_NAME_MAX + 1];
} ProtoPlayer;

typedef struct
{
    uint16_t x;
    uint16_t y;
    uint8_t color;
} ProtoPlacePixel;

typedef struct
{
    uint32_t client_id;
    uint16_t canvas_width;
    uint16_t canvas_height;
    uint32_t cooldown_ms;
    uint8_t palette_size;
} ProtoWelcome;

typedef struct
{
    uint16_t width;
    uint16_t height;
} ProtoSnapshotHeader;

typedef struct
{
    uint16_t x;
    uint16_t y;
    uint8_t color;
    uint32_t placed_by_client_id;
} ProtoPixelUpdate;

typedef struct
{
    uint32_t cooldown_ms;
} ProtoPlaceAck;

typedef struct
{
    uint8_t reason;
    uint32_t remaining_ms;
} ProtoPlaceReject;

typedef struct
{
    uint8_t pixels_left;
    uint8_t pixel_budget;
    uint32_t next_pixel_ms;
    uint32_t refill_ms;
} ProtoBudget;

typedef struct
{
    char pin[PROTO_PIN_MAX + 1];
    uint8_t action;
    uint8_t pixel_budget;
    uint32_t refill_ms;
} ProtoAdmin;

typedef struct
{
    uint8_t action;
    uint8_t result;
} ProtoAdminReply;

void proto_write_u16(uint8_t *dst, uint16_t v);
void proto_write_u32(uint8_t *dst, uint32_t v);
uint16_t proto_read_u16(const uint8_t *src);
uint32_t proto_read_u32(const uint8_t *src);

bool proto_encode_header(uint8_t *dst, size_t dst_cap, uint8_t type, uint32_t payload_len);
bool proto_decode_header(const uint8_t *src, size_t src_len, ProtoFrameHeader *out);

size_t proto_encode_hello(uint8_t *dst, size_t dst_cap, const ProtoHello *msg);
size_t proto_encode_place_pixel(uint8_t *dst, size_t dst_cap, const ProtoPlacePixel *msg);
size_t proto_encode_welcome(uint8_t *dst, size_t dst_cap, const ProtoWelcome *msg);
size_t proto_encode_pixel_update(uint8_t *dst, size_t dst_cap, const ProtoPixelUpdate *msg);
size_t proto_encode_place_ack(uint8_t *dst, size_t dst_cap, const ProtoPlaceAck *msg);
size_t proto_encode_place_reject(uint8_t *dst, size_t dst_cap, const ProtoPlaceReject *msg);
size_t proto_encode_budget(uint8_t *dst, size_t dst_cap, const ProtoBudget *msg);
size_t proto_encode_player_joined(uint8_t *dst, size_t dst_cap, const ProtoPlayer *msg);
size_t proto_encode_player_left(uint8_t *dst, size_t dst_cap, uint32_t client_id);
size_t proto_encode_name_taken(uint8_t *dst, size_t dst_cap);
size_t proto_encode_admin(uint8_t *dst, size_t dst_cap, const ProtoAdmin *msg);
size_t proto_encode_admin_result(uint8_t *dst, size_t dst_cap, const ProtoAdminReply *msg);
size_t proto_encode_canvas_snapshot(uint8_t *dst, size_t dst_cap,
                                    uint16_t width, uint16_t height,
                                    const uint8_t *pixels);

bool proto_decode_hello(const uint8_t *payload, size_t payload_len, ProtoHello *out);
bool proto_decode_place_pixel(const uint8_t *payload, size_t payload_len, ProtoPlacePixel *out);
bool proto_decode_welcome(const uint8_t *payload, size_t payload_len, ProtoWelcome *out);
bool proto_decode_snapshot_header(const uint8_t *payload, size_t payload_len,
                                  ProtoSnapshotHeader *out, const uint8_t **out_pixels);
bool proto_decode_pixel_update(const uint8_t *payload, size_t payload_len, ProtoPixelUpdate *out);
bool proto_decode_place_ack(const uint8_t *payload, size_t payload_len, ProtoPlaceAck *out);
bool proto_decode_place_reject(const uint8_t *payload, size_t payload_len, ProtoPlaceReject *out);
bool proto_decode_budget(const uint8_t *payload, size_t payload_len, ProtoBudget *out);
bool proto_decode_player_joined(const uint8_t *payload, size_t payload_len, ProtoPlayer *out);
bool proto_decode_player_left(const uint8_t *payload, size_t payload_len, uint32_t *out_client_id);
bool proto_decode_admin(const uint8_t *payload, size_t payload_len, ProtoAdmin *out);
bool proto_decode_admin_result(const uint8_t *payload, size_t payload_len, ProtoAdminReply *out);

bool proto_name_is_valid(const char *name);
bool proto_pin_is_valid(const char *pin);

const char *proto_reject_reason_str(uint8_t reason);

typedef enum
{
    DISCOVER_REQ = 0x01,
    DISCOVER_REPLY = 0x02
} ProtoDiscoverType;

typedef struct
{
    uint8_t proto_version;
} ProtoDiscoverReq;

typedef struct
{
    uint8_t proto_version;
    uint16_t tcp_port;
} ProtoDiscoverReply;

size_t proto_encode_discover_req(uint8_t *dst, size_t dst_cap, const ProtoDiscoverReq *msg);
bool proto_decode_discover_req(const uint8_t *src, size_t src_len, ProtoDiscoverReq *out);
size_t proto_encode_discover_reply(uint8_t *dst, size_t dst_cap, const ProtoDiscoverReply *msg);
bool proto_decode_discover_reply(const uint8_t *src, size_t src_len, ProtoDiscoverReply *out);

#define PROTO_CURSOR_UPDATE_SIZE 13u
#define PROTO_CURSOR_BATCH_HEADER_SIZE 6u
#define PROTO_CURSOR_ENTRY_SIZE 8u
#define PROTO_CURSOR_BATCH_MAX 64u
#define PROTO_CURSOR_BATCH_MAX_SIZE \
    (PROTO_CURSOR_BATCH_HEADER_SIZE + PROTO_CURSOR_BATCH_MAX * PROTO_CURSOR_ENTRY_SIZE)
#define PROTO_CURSOR_HIDDEN 0xFFFFu

typedef enum
{
    CURSOR_UPDATE = 0x03,
    CURSOR_BATCH = 0x04
} ProtoCursorType;

typedef struct
{
    uint32_t client_id;
    uint16_t x;
    uint16_t y;
} ProtoCursor;

size_t proto_encode_cursor_update(uint8_t *dst, size_t dst_cap, const ProtoCursor *msg);
bool proto_decode_cursor_update(const uint8_t *src, size_t src_len, ProtoCursor *out);
size_t proto_encode_cursor_batch(uint8_t *dst, size_t dst_cap,
                                 const ProtoCursor *cursors, size_t count);
bool proto_decode_cursor_batch(const uint8_t *src, size_t src_len,
                               ProtoCursor *out, size_t out_cap, size_t *out_count);

#endif
