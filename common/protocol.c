#include "protocol.h"
#include <string.h>

const ProtoColor PROTO_DEFAULT_PALETTE[PROTO_PALETTE_MAX] = {
    {0xFF, 0xFF, 0xFF},
    {0xCC, 0xCC, 0xCC},
    {0x55, 0x55, 0x55},
    {0x11, 0x11, 0x11},
    {0xFF, 0x85, 0xC0},
    {0xFF, 0x41, 0x36},
    {0x85, 0x14, 0x4B},
    {0x8B, 0x5A, 0x2B},
    {0xFF, 0x85, 0x1B},
    {0xFF, 0xDC, 0x00},
    {0x2E, 0xCC, 0x40},
    {0x00, 0x74, 0x3F},
    {0x39, 0xCC, 0xCC},
    {0x00, 0x74, 0xD9},
    {0x3D, 0x34, 0x8B},
    {0xB1, 0x0D, 0xC9}
};

void proto_write_u16(uint8_t *dst, uint16_t v)
{
    dst[0] = (uint8_t)((v >> 8) & 0xFFu);
    dst[1] = (uint8_t)(v & 0xFFu);
}

void proto_write_u32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)((v >> 24) & 0xFFu);
    dst[1] = (uint8_t)((v >> 16) & 0xFFu);
    dst[2] = (uint8_t)((v >> 8) & 0xFFu);
    dst[3] = (uint8_t)(v & 0xFFu);
}

uint16_t proto_read_u16(const uint8_t *src)
{
    return (uint16_t)(((uint16_t)src[0] << 8) | (uint16_t)src[1]);
}

uint32_t proto_read_u32(const uint8_t *src)
{
    return ((uint32_t)src[0] << 24) |
           ((uint32_t)src[1] << 16) |
           ((uint32_t)src[2] << 8) |
           ((uint32_t)src[3]);
}

bool proto_encode_header(uint8_t *dst, size_t dst_cap, uint8_t type, uint32_t payload_len)
{
    if (dst == NULL || dst_cap < PROTO_HEADER_SIZE)
    {
        return false;
    }
    if (payload_len > PROTO_MAX_PAYLOAD_SIZE)
    {
        return false;
    }
    dst[0] = type;
    proto_write_u32(dst + 1, payload_len);
    return true;
}

bool proto_decode_header(const uint8_t *src, size_t src_len, ProtoFrameHeader *out)
{
    if (src == NULL || out == NULL || src_len < PROTO_HEADER_SIZE)
    {
        return false;
    }
    out->type = src[0];
    out->payload_len = proto_read_u32(src + 1);
    return true;
}

bool proto_name_is_valid(const char *name)
{
    if (name == NULL)
    {
        return false;
    }
    size_t len = strlen(name);
    if (len == 0 || len > PROTO_NAME_MAX || name[0] == ' ' || name[len - 1] == ' ')
    {
        return false;
    }
    for (size_t i = 0; i < len; i++)
    {
        if (name[i] < ' ' || name[i] > '~')
        {
            return false;
        }
    }
    return true;
}

bool proto_pin_is_valid(const char *pin)
{
    if (pin == NULL)
    {
        return false;
    }
    size_t len = strlen(pin);
    if (len < PROTO_PIN_MIN || len > PROTO_PIN_MAX)
    {
        return false;
    }
    for (size_t i = 0; i < len; i++)
    {
        if (pin[i] < '0' || pin[i] > '9')
        {
            return false;
        }
    }
    return true;
}

static size_t write_name(uint8_t *dst, const char *name)
{
    size_t len = strlen(name);
    dst[0] = (uint8_t)len;
    memcpy(dst + 1, name, len);
    return 1 + len;
}

static bool read_name(const uint8_t *src, size_t available, char *out)
{
    if (available < 1)
    {
        return false;
    }
    size_t len = src[0];
    if (len > PROTO_NAME_MAX || available != 1 + len)
    {
        return false;
    }
    memcpy(out, src + 1, len);
    out[len] = '\0';
    return proto_name_is_valid(out);
}

size_t proto_encode_hello(uint8_t *dst, size_t dst_cap, const ProtoHello *msg)
{
    if (dst == NULL || msg == NULL)
    {
        return 0;
    }
    bool has_name = msg->name[0] != '\0';
    if (has_name && !proto_name_is_valid(msg->name))
    {
        return 0;
    }
    size_t payload_len = has_name ? 2 + strlen(msg->name) : PROTO_HELLO_PAYLOAD_SIZE;
    const size_t total = PROTO_HEADER_SIZE + payload_len;
    if (dst_cap < total ||
        !proto_encode_header(dst, dst_cap, (uint8_t)MSG_HELLO, (uint32_t)payload_len))
    {
        return 0;
    }
    dst[PROTO_HEADER_SIZE] = msg->proto_version;
    if (has_name)
    {
        write_name(dst + PROTO_HEADER_SIZE + 1, msg->name);
    }
    return total;
}

size_t proto_encode_place_pixel(uint8_t *dst, size_t dst_cap, const ProtoPlacePixel *msg)
{
    const size_t total = PROTO_HEADER_SIZE + PROTO_PLACE_PIXEL_PAYLOAD_SIZE;
    if (dst == NULL || msg == NULL || dst_cap < total)
    {
        return 0;
    }
    if (!proto_encode_header(dst, dst_cap, (uint8_t)MSG_PLACE_PIXEL, PROTO_PLACE_PIXEL_PAYLOAD_SIZE))
    {
        return 0;
    }
    uint8_t *p = dst + PROTO_HEADER_SIZE;
    proto_write_u16(p + 0, msg->x);
    proto_write_u16(p + 2, msg->y);
    p[4] = msg->color;
    return total;
}

size_t proto_encode_welcome(uint8_t *dst, size_t dst_cap, const ProtoWelcome *msg)
{
    const size_t total = PROTO_HEADER_SIZE + PROTO_WELCOME_PAYLOAD_SIZE;
    if (dst == NULL || msg == NULL || dst_cap < total)
    {
        return 0;
    }
    if (!proto_encode_header(dst, dst_cap, (uint8_t)MSG_WELCOME, PROTO_WELCOME_PAYLOAD_SIZE))
    {
        return 0;
    }
    uint8_t *p = dst + PROTO_HEADER_SIZE;
    proto_write_u32(p + 0, msg->client_id);
    proto_write_u16(p + 4, msg->canvas_width);
    proto_write_u16(p + 6, msg->canvas_height);
    proto_write_u32(p + 8, msg->cooldown_ms);
    p[12] = msg->palette_size;
    return total;
}

size_t proto_encode_pixel_update(uint8_t *dst, size_t dst_cap, const ProtoPixelUpdate *msg)
{
    const size_t total = PROTO_HEADER_SIZE + PROTO_PIXEL_UPDATE_PAYLOAD_SIZE;
    if (dst == NULL || msg == NULL || dst_cap < total)
    {
        return 0;
    }
    if (!proto_encode_header(dst, dst_cap, (uint8_t)MSG_PIXEL_UPDATE, PROTO_PIXEL_UPDATE_PAYLOAD_SIZE))
    {
        return 0;
    }
    uint8_t *p = dst + PROTO_HEADER_SIZE;
    proto_write_u16(p + 0, msg->x);
    proto_write_u16(p + 2, msg->y);
    p[4] = msg->color;
    proto_write_u32(p + 5, msg->placed_by_client_id);
    return total;
}

size_t proto_encode_place_ack(uint8_t *dst, size_t dst_cap, const ProtoPlaceAck *msg)
{
    const size_t total = PROTO_HEADER_SIZE + PROTO_PLACE_ACK_PAYLOAD_SIZE;
    if (dst == NULL || msg == NULL || dst_cap < total)
    {
        return 0;
    }
    if (!proto_encode_header(dst, dst_cap, (uint8_t)MSG_PLACE_ACK, PROTO_PLACE_ACK_PAYLOAD_SIZE))
    {
        return 0;
    }
    proto_write_u32(dst + PROTO_HEADER_SIZE, msg->cooldown_ms);
    return total;
}

size_t proto_encode_place_reject(uint8_t *dst, size_t dst_cap, const ProtoPlaceReject *msg)
{
    const size_t total = PROTO_HEADER_SIZE + PROTO_PLACE_REJECT_PAYLOAD_SIZE;
    if (dst == NULL || msg == NULL || dst_cap < total)
    {
        return 0;
    }
    if (!proto_encode_header(dst, dst_cap, (uint8_t)MSG_PLACE_REJECT, PROTO_PLACE_REJECT_PAYLOAD_SIZE))
    {
        return 0;
    }
    uint8_t *p = dst + PROTO_HEADER_SIZE;
    p[0] = msg->reason;
    proto_write_u32(p + 1, msg->remaining_ms);
    return total;
}

size_t proto_encode_canvas_snapshot(uint8_t *dst, size_t dst_cap,
                                    uint16_t width, uint16_t height,
                                    const uint8_t *pixels)
{
    if (dst == NULL || pixels == NULL || width == 0 || height == 0)
    {
        return 0;
    }
    size_t pixel_count = (size_t)width * (size_t)height;
    if (pixel_count > (size_t)PROTO_MAX_PAYLOAD_SIZE - PROTO_SNAPSHOT_HEADER_SIZE)
    {
        return 0;
    }
    uint32_t payload_len = (uint32_t)(PROTO_SNAPSHOT_HEADER_SIZE + pixel_count);
    size_t total = PROTO_HEADER_SIZE + (size_t)payload_len;
    if (dst_cap < total)
    {
        return 0;
    }
    if (!proto_encode_header(dst, dst_cap, (uint8_t)MSG_CANVAS_SNAPSHOT, payload_len))
    {
        return 0;
    }
    uint8_t *p = dst + PROTO_HEADER_SIZE;
    proto_write_u16(p + 0, width);
    proto_write_u16(p + 2, height);
    memcpy(p + PROTO_SNAPSHOT_HEADER_SIZE, pixels, pixel_count);
    return total;
}

bool proto_decode_hello(const uint8_t *payload, size_t payload_len, ProtoHello *out)
{
    if (payload == NULL || out == NULL || payload_len < PROTO_HELLO_PAYLOAD_SIZE)
    {
        return false;
    }
    out->proto_version = payload[0];
    out->name[0] = '\0';
    if (payload_len == PROTO_HELLO_PAYLOAD_SIZE)
    {
        return true;
    }
    return read_name(payload + 1, payload_len - 1, out->name);
}

bool proto_decode_place_pixel(const uint8_t *payload, size_t payload_len, ProtoPlacePixel *out)
{
    if (payload == NULL || out == NULL || payload_len != PROTO_PLACE_PIXEL_PAYLOAD_SIZE)
    {
        return false;
    }
    out->x = proto_read_u16(payload + 0);
    out->y = proto_read_u16(payload + 2);
    out->color = payload[4];
    return true;
}

bool proto_decode_welcome(const uint8_t *payload, size_t payload_len, ProtoWelcome *out)
{
    if (payload == NULL || out == NULL || payload_len != PROTO_WELCOME_PAYLOAD_SIZE)
    {
        return false;
    }
    out->client_id = proto_read_u32(payload + 0);
    out->canvas_width = proto_read_u16(payload + 4);
    out->canvas_height = proto_read_u16(payload + 6);
    out->cooldown_ms = proto_read_u32(payload + 8);
    out->palette_size = payload[12];
    return true;
}

bool proto_decode_snapshot_header(const uint8_t *payload, size_t payload_len,
                                  ProtoSnapshotHeader *out, const uint8_t **out_pixels)
{
    if (payload == NULL || out == NULL || payload_len < PROTO_SNAPSHOT_HEADER_SIZE)
    {
        return false;
    }
    uint16_t w = proto_read_u16(payload + 0);
    uint16_t h = proto_read_u16(payload + 2);
    if (w == 0 || h == 0)
    {
        return false;
    }
    size_t expected_pixels = (size_t)w * (size_t)h;
    if (payload_len - PROTO_SNAPSHOT_HEADER_SIZE != expected_pixels)
    {
        return false;
    }
    out->width = w;
    out->height = h;
    if (out_pixels != NULL)
    {
        *out_pixels = payload + PROTO_SNAPSHOT_HEADER_SIZE;
    }
    return true;
}

bool proto_decode_pixel_update(const uint8_t *payload, size_t payload_len, ProtoPixelUpdate *out)
{
    if (payload == NULL || out == NULL || payload_len != PROTO_PIXEL_UPDATE_PAYLOAD_SIZE)
    {
        return false;
    }
    out->x = proto_read_u16(payload + 0);
    out->y = proto_read_u16(payload + 2);
    out->color = payload[4];
    out->placed_by_client_id = proto_read_u32(payload + 5);
    return true;
}

bool proto_decode_place_ack(const uint8_t *payload, size_t payload_len, ProtoPlaceAck *out)
{
    if (payload == NULL || out == NULL || payload_len != PROTO_PLACE_ACK_PAYLOAD_SIZE)
    {
        return false;
    }
    out->cooldown_ms = proto_read_u32(payload + 0);
    return true;
}

bool proto_decode_place_reject(const uint8_t *payload, size_t payload_len, ProtoPlaceReject *out)
{
    if (payload == NULL || out == NULL || payload_len != PROTO_PLACE_REJECT_PAYLOAD_SIZE)
    {
        return false;
    }
    out->reason = payload[0];
    out->remaining_ms = proto_read_u32(payload + 1);
    return true;
}

size_t proto_encode_budget(uint8_t *dst, size_t dst_cap, const ProtoBudget *msg)
{
    const size_t total = PROTO_HEADER_SIZE + PROTO_BUDGET_PAYLOAD_SIZE;
    if (dst == NULL || msg == NULL || dst_cap < total)
    {
        return 0;
    }
    if (!proto_encode_header(dst, dst_cap, (uint8_t)MSG_BUDGET, PROTO_BUDGET_PAYLOAD_SIZE))
    {
        return 0;
    }
    uint8_t *payload = dst + PROTO_HEADER_SIZE;
    payload[0] = msg->pixels_left;
    payload[1] = msg->pixel_budget;
    proto_write_u32(payload + 2, msg->next_pixel_ms);
    proto_write_u32(payload + 6, msg->refill_ms);
    return total;
}

size_t proto_encode_player_joined(uint8_t *dst, size_t dst_cap, const ProtoPlayer *msg)
{
    if (dst == NULL || msg == NULL || !proto_name_is_valid(msg->name))
    {
        return 0;
    }
    size_t payload_len = 5 + strlen(msg->name);
    const size_t total = PROTO_HEADER_SIZE + payload_len;
    if (dst_cap < total ||
        !proto_encode_header(dst, dst_cap, (uint8_t)MSG_PLAYER_JOINED, (uint32_t)payload_len))
    {
        return 0;
    }
    proto_write_u32(dst + PROTO_HEADER_SIZE, msg->client_id);
    write_name(dst + PROTO_HEADER_SIZE + 4, msg->name);
    return total;
}

bool proto_decode_player_joined(const uint8_t *payload, size_t payload_len, ProtoPlayer *out)
{
    if (payload == NULL || out == NULL || payload_len < 5)
    {
        return false;
    }
    out->client_id = proto_read_u32(payload);
    return read_name(payload + 4, payload_len - 4, out->name);
}

size_t proto_encode_player_left(uint8_t *dst, size_t dst_cap, uint32_t client_id)
{
    const size_t total = PROTO_HEADER_SIZE + PROTO_PLAYER_LEFT_PAYLOAD_SIZE;
    if (dst == NULL || dst_cap < total ||
        !proto_encode_header(dst, dst_cap, (uint8_t)MSG_PLAYER_LEFT,
                             PROTO_PLAYER_LEFT_PAYLOAD_SIZE))
    {
        return 0;
    }
    proto_write_u32(dst + PROTO_HEADER_SIZE, client_id);
    return total;
}

bool proto_decode_player_left(const uint8_t *payload, size_t payload_len, uint32_t *out_client_id)
{
    if (payload == NULL || out_client_id == NULL || payload_len != PROTO_PLAYER_LEFT_PAYLOAD_SIZE)
    {
        return false;
    }
    *out_client_id = proto_read_u32(payload);
    return true;
}

size_t proto_encode_name_taken(uint8_t *dst, size_t dst_cap)
{
    if (dst == NULL || !proto_encode_header(dst, dst_cap, (uint8_t)MSG_NAME_TAKEN, 0))
    {
        return 0;
    }
    return PROTO_HEADER_SIZE;
}

size_t proto_encode_admin(uint8_t *dst, size_t dst_cap, const ProtoAdmin *msg)
{
    if (dst == NULL || msg == NULL || !proto_pin_is_valid(msg->pin) ||
        msg->action > ADMIN_CLEAR_CANVAS)
    {
        return 0;
    }
    size_t pin_len = strlen(msg->pin);
    size_t payload_len = 7 + pin_len;
    const size_t total = PROTO_HEADER_SIZE + payload_len;
    if (dst_cap < total ||
        !proto_encode_header(dst, dst_cap, (uint8_t)MSG_ADMIN, (uint32_t)payload_len))
    {
        return 0;
    }
    uint8_t *payload = dst + PROTO_HEADER_SIZE;
    payload[0] = msg->action;
    payload[1] = msg->pixel_budget;
    proto_write_u32(payload + 2, msg->refill_ms);
    payload[6] = (uint8_t)pin_len;
    memcpy(payload + 7, msg->pin, pin_len);
    return total;
}

bool proto_decode_admin(const uint8_t *payload, size_t payload_len, ProtoAdmin *out)
{
    if (payload == NULL || out == NULL || payload_len < 7)
    {
        return false;
    }
    size_t pin_len = payload[6];
    if (pin_len > PROTO_PIN_MAX || payload_len != 7 + pin_len || payload[0] > ADMIN_CLEAR_CANVAS)
    {
        return false;
    }
    out->action = payload[0];
    out->pixel_budget = payload[1];
    out->refill_ms = proto_read_u32(payload + 2);
    memcpy(out->pin, payload + 7, pin_len);
    out->pin[pin_len] = '\0';
    return proto_pin_is_valid(out->pin);
}

size_t proto_encode_admin_result(uint8_t *dst, size_t dst_cap, const ProtoAdminReply *msg)
{
    const size_t total = PROTO_HEADER_SIZE + PROTO_ADMIN_RESULT_PAYLOAD_SIZE;
    if (dst == NULL || msg == NULL || dst_cap < total ||
        !proto_encode_header(dst, dst_cap, (uint8_t)MSG_ADMIN_RESULT,
                             PROTO_ADMIN_RESULT_PAYLOAD_SIZE))
    {
        return 0;
    }
    dst[PROTO_HEADER_SIZE] = msg->action;
    dst[PROTO_HEADER_SIZE + 1] = msg->result;
    return total;
}

bool proto_decode_admin_result(const uint8_t *payload, size_t payload_len, ProtoAdminReply *out)
{
    if (payload == NULL || out == NULL || payload_len != PROTO_ADMIN_RESULT_PAYLOAD_SIZE)
    {
        return false;
    }
    out->action = payload[0];
    out->result = payload[1];
    return true;
}

bool proto_decode_budget(const uint8_t *payload, size_t payload_len, ProtoBudget *out)
{
    if (payload == NULL || out == NULL || payload_len != PROTO_BUDGET_PAYLOAD_SIZE)
    {
        return false;
    }
    out->pixels_left = payload[0];
    out->pixel_budget = payload[1];
    out->next_pixel_ms = proto_read_u32(payload + 2);
    out->refill_ms = proto_read_u32(payload + 6);
    return true;
}

const char *proto_reject_reason_str(uint8_t reason)
{
    switch ((ProtoRejectReason)reason)
    {
    case REJECT_NONE:
        return "none";
    case REJECT_COOLDOWN:
        return "cooldown active";
    case REJECT_OUT_OF_BOUNDS:
        return "coordinates out of bounds";
    case REJECT_INVALID_COLOR:
        return "invalid color";
    case REJECT_PROTOCOL_ERROR:
        return "protocol error";
    default:
        return "unknown rejection reason";
    }
}

static bool has_discovery_magic(const uint8_t *src)
{
    return src[0] == (uint8_t)PROTO_DISCOVERY_MAGIC_0 &&
           src[1] == (uint8_t)PROTO_DISCOVERY_MAGIC_1 &&
           src[2] == (uint8_t)PROTO_DISCOVERY_MAGIC_2 &&
           src[3] == (uint8_t)PROTO_DISCOVERY_MAGIC_3;
}

size_t proto_encode_discover_req(uint8_t *dst, size_t dst_cap, const ProtoDiscoverReq *msg)
{
    if (dst == NULL || msg == NULL || dst_cap < PROTO_DISCOVER_REQ_SIZE)
    {
        return 0;
    }
    dst[0] = (uint8_t)PROTO_DISCOVERY_MAGIC_0;
    dst[1] = (uint8_t)PROTO_DISCOVERY_MAGIC_1;
    dst[2] = (uint8_t)PROTO_DISCOVERY_MAGIC_2;
    dst[3] = (uint8_t)PROTO_DISCOVERY_MAGIC_3;
    dst[4] = (uint8_t)DISCOVER_REQ;
    dst[5] = msg->proto_version;
    return PROTO_DISCOVER_REQ_SIZE;
}

bool proto_decode_discover_req(const uint8_t *src, size_t src_len, ProtoDiscoverReq *out)
{
    if (src == NULL || out == NULL || src_len != PROTO_DISCOVER_REQ_SIZE)
    {
        return false;
    }
    if (!has_discovery_magic(src) || src[4] != (uint8_t)DISCOVER_REQ)
    {
        return false;
    }
    out->proto_version = src[5];
    return true;
}

size_t proto_encode_discover_reply(uint8_t *dst, size_t dst_cap, const ProtoDiscoverReply *msg)
{
    if (dst == NULL || msg == NULL || dst_cap < PROTO_DISCOVER_REPLY_SIZE || msg->tcp_port == 0)
    {
        return 0;
    }
    dst[0] = (uint8_t)PROTO_DISCOVERY_MAGIC_0;
    dst[1] = (uint8_t)PROTO_DISCOVERY_MAGIC_1;
    dst[2] = (uint8_t)PROTO_DISCOVERY_MAGIC_2;
    dst[3] = (uint8_t)PROTO_DISCOVERY_MAGIC_3;
    dst[4] = (uint8_t)DISCOVER_REPLY;
    dst[5] = msg->proto_version;
    proto_write_u16(dst + 6, msg->tcp_port);
    return PROTO_DISCOVER_REPLY_SIZE;
}

bool proto_decode_discover_reply(const uint8_t *src, size_t src_len, ProtoDiscoverReply *out)
{
    if (src == NULL || out == NULL || src_len != PROTO_DISCOVER_REPLY_SIZE)
    {
        return false;
    }
    if (!has_discovery_magic(src) || src[4] != (uint8_t)DISCOVER_REPLY)
    {
        return false;
    }
    uint16_t port = proto_read_u16(src + 6);
    if (port == 0)
    {
        return false;
    }
    out->proto_version = src[5];
    out->tcp_port = port;
    return true;
}

static void write_udp_header(uint8_t *dst, uint8_t type)
{
    dst[0] = (uint8_t)PROTO_DISCOVERY_MAGIC_0;
    dst[1] = (uint8_t)PROTO_DISCOVERY_MAGIC_1;
    dst[2] = (uint8_t)PROTO_DISCOVERY_MAGIC_2;
    dst[3] = (uint8_t)PROTO_DISCOVERY_MAGIC_3;
    dst[4] = type;
}

static void write_cursor(uint8_t *dst, const ProtoCursor *cursor)
{
    proto_write_u32(dst, cursor->client_id);
    proto_write_u16(dst + 4, cursor->x);
    proto_write_u16(dst + 6, cursor->y);
}

static void read_cursor(const uint8_t *src, ProtoCursor *cursor)
{
    cursor->client_id = proto_read_u32(src);
    cursor->x = proto_read_u16(src + 4);
    cursor->y = proto_read_u16(src + 6);
}

size_t proto_encode_cursor_update(uint8_t *dst, size_t dst_cap, const ProtoCursor *msg)
{
    if (dst == NULL || msg == NULL || dst_cap < PROTO_CURSOR_UPDATE_SIZE)
    {
        return 0;
    }
    write_udp_header(dst, (uint8_t)CURSOR_UPDATE);
    write_cursor(dst + 5, msg);
    return PROTO_CURSOR_UPDATE_SIZE;
}

bool proto_decode_cursor_update(const uint8_t *src, size_t src_len, ProtoCursor *out)
{
    if (src == NULL || out == NULL || src_len != PROTO_CURSOR_UPDATE_SIZE)
    {
        return false;
    }
    if (!has_discovery_magic(src) || src[4] != (uint8_t)CURSOR_UPDATE)
    {
        return false;
    }
    read_cursor(src + 5, out);
    return true;
}

size_t proto_encode_cursor_batch(uint8_t *dst, size_t dst_cap,
                                 const ProtoCursor *cursors, size_t count)
{
    size_t size = PROTO_CURSOR_BATCH_HEADER_SIZE + count * PROTO_CURSOR_ENTRY_SIZE;
    if (dst == NULL || (cursors == NULL && count > 0) || count > PROTO_CURSOR_BATCH_MAX ||
        dst_cap < size)
    {
        return 0;
    }
    write_udp_header(dst, (uint8_t)CURSOR_BATCH);
    dst[5] = (uint8_t)count;
    for (size_t i = 0; i < count; i++)
    {
        write_cursor(dst + PROTO_CURSOR_BATCH_HEADER_SIZE + i * PROTO_CURSOR_ENTRY_SIZE,
                     &cursors[i]);
    }
    return size;
}

bool proto_decode_cursor_batch(const uint8_t *src, size_t src_len,
                               ProtoCursor *out, size_t out_cap, size_t *out_count)
{
    if (src == NULL || out == NULL || out_count == NULL ||
        src_len < PROTO_CURSOR_BATCH_HEADER_SIZE)
    {
        return false;
    }
    if (!has_discovery_magic(src) || src[4] != (uint8_t)CURSOR_BATCH)
    {
        return false;
    }
    size_t count = src[5];
    if (count > out_cap ||
        src_len != PROTO_CURSOR_BATCH_HEADER_SIZE + count * PROTO_CURSOR_ENTRY_SIZE)
    {
        return false;
    }
    for (size_t i = 0; i < count; i++)
    {
        read_cursor(src + PROTO_CURSOR_BATCH_HEADER_SIZE + i * PROTO_CURSOR_ENTRY_SIZE, &out[i]);
    }
    *out_count = count;
    return true;
}
