/*
  TCP wire protocol constants, color palette, message types, and
  explicit big-endian encode/decode helpers used by the client networking module.

  Pure C99: includes no OS socket headers or Raylib headers so it is safe to
  include anywhere.
 */
#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Protocol defaults & limits */
#define PROTO_VERSION 1u
#define PROTO_DEFAULT_TCP_PORT 7777u
#define PROTO_DEFAULT_DISCOVERY_PORT 7779u
#define PROTO_HEADER_SIZE 5u
#define PROTO_MAX_PAYLOAD_SIZE (1024u * 1024u)
#define PROTO_PALETTE_MAX 16u

/* UDP server autodiscovery constants */
#define PROTO_DISCOVERY_MAGIC_0 'C'
#define PROTO_DISCOVERY_MAGIC_1 'N'
#define PROTO_DISCOVERY_MAGIC_2 'V'
#define PROTO_DISCOVERY_MAGIC_3 'S'
#define PROTO_DISCOVER_REQ_SIZE 6u
#define PROTO_DISCOVER_REPLY_SIZE 8u

/* Fixed payload sizes (bytes, excluding 5-byte frame header) */
#define PROTO_HELLO_PAYLOAD_SIZE 1u
#define PROTO_PLACE_PIXEL_PAYLOAD_SIZE 5u
#define PROTO_WELCOME_PAYLOAD_SIZE 13u
#define PROTO_SNAPSHOT_HEADER_SIZE 4u
#define PROTO_PIXEL_UPDATE_PAYLOAD_SIZE 9u
#define PROTO_PLACE_ACK_PAYLOAD_SIZE 4u
#define PROTO_PLACE_REJECT_PAYLOAD_SIZE 5u

/* Shared RGB palette entry (plain bytes, independent of Raylib's Color) */
typedef struct
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
} ProtoColor;

extern const ProtoColor PROTO_DEFAULT_PALETTE[PROTO_PALETTE_MAX];

/* TCP message type IDs */
typedef enum
{
    /* Client to Server */
    MSG_HELLO = 0x01,
    MSG_PLACE_PIXEL = 0x02,

    /* Server to Client */
    MSG_WELCOME = 0x81,
    MSG_CANVAS_SNAPSHOT = 0x82,
    MSG_PIXEL_UPDATE = 0x83,
    MSG_PLACE_ACK = 0x84,
    MSG_PLACE_REJECT = 0x85
} ProtoMsgType;

/* Rejection reason codes in MSG_PLACE_REJECT */
typedef enum
{
    REJECT_NONE = 0,
    REJECT_COOLDOWN = 1,
    REJECT_OUT_OF_BOUNDS = 2,
    REJECT_INVALID_COLOR = 3,
    REJECT_PROTOCOL_ERROR = 4
} ProtoRejectReason;

/* Decoded TCP frame header */
typedef struct
{
    uint8_t type;
    uint32_t payload_len;
} ProtoFrameHeader;

/* Client -> Server payloads */
typedef struct
{
    uint8_t proto_version;
} ProtoHello;

typedef struct
{
    uint16_t x;
    uint16_t y;
    uint8_t color;
} ProtoPlacePixel;

/* Server -> Client payloads */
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
    // Actual pixel color bytes come right after in row-major order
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

/* Low-level big-endian integer helpers */
void proto_write_u16(uint8_t *dst, uint16_t v);
void proto_write_u32(uint8_t *dst, uint32_t v);
uint16_t proto_read_u16(const uint8_t *src);
uint32_t proto_read_u32(const uint8_t *src);

/* Frame header encode/decode */
bool proto_encode_header(uint8_t *dst, size_t dst_cap, uint8_t type, uint32_t payload_len);
bool proto_decode_header(const uint8_t *src, size_t src_len, ProtoFrameHeader *out);

/* Full framed message encoders (return total bytes written, or 0 on error) */
size_t proto_encode_hello(uint8_t *dst, size_t dst_cap, const ProtoHello *msg);
size_t proto_encode_place_pixel(uint8_t *dst, size_t dst_cap, const ProtoPlacePixel *msg);
size_t proto_encode_welcome(uint8_t *dst, size_t dst_cap, const ProtoWelcome *msg);
size_t proto_encode_pixel_update(uint8_t *dst, size_t dst_cap, const ProtoPixelUpdate *msg);
size_t proto_encode_place_ack(uint8_t *dst, size_t dst_cap, const ProtoPlaceAck *msg);
size_t proto_encode_place_reject(uint8_t *dst, size_t dst_cap, const ProtoPlaceReject *msg);
size_t proto_encode_canvas_snapshot(uint8_t *dst, size_t dst_cap,
                                    uint16_t width, uint16_t height,
                                    const uint8_t *pixels);

/* Payload decoders (src points to payload bytes AFTER the 5-byte frame header) */
bool proto_decode_hello(const uint8_t *payload, size_t payload_len, ProtoHello *out);
bool proto_decode_place_pixel(const uint8_t *payload, size_t payload_len, ProtoPlacePixel *out);
bool proto_decode_welcome(const uint8_t *payload, size_t payload_len, ProtoWelcome *out);
bool proto_decode_snapshot_header(const uint8_t *payload, size_t payload_len,
                                  ProtoSnapshotHeader *out, const uint8_t **out_pixels);
bool proto_decode_pixel_update(const uint8_t *payload, size_t payload_len, ProtoPixelUpdate *out);
bool proto_decode_place_ack(const uint8_t *payload, size_t payload_len, ProtoPlaceAck *out);
bool proto_decode_place_reject(const uint8_t *payload, size_t payload_len, ProtoPlaceReject *out);

/* Human-readable string for rejection reasons */
const char *proto_reject_reason_str(uint8_t reason);

/* UDP server autodiscovery packet types & structs */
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

/* UDP discovery packet encoders/decoders (return bytes written or 0 on error) */
size_t proto_encode_discover_req(uint8_t *dst, size_t dst_cap, const ProtoDiscoverReq *msg);
bool proto_decode_discover_req(const uint8_t *src, size_t src_len, ProtoDiscoverReq *out);
size_t proto_encode_discover_reply(uint8_t *dst, size_t dst_cap, const ProtoDiscoverReply *msg);
bool proto_decode_discover_reply(const uint8_t *src, size_t src_len, ProtoDiscoverReply *out);

#endif /* PROTOCOL_H */
