# Client Networking Guide (`client/net_client.h`)

This document describes the **TCP wire protocol** and **GUI C API** used by the **Client Networking**. It is meant as a reference so server and GUI teammates can see exactly what the client sends, expects to receive, and exposes.

> **Note on Autodiscovery:** Right now the client connects directly via `net_client_connect(nc, host, port)` (e.g., `"127.0.0.1"`, `7777`).

---

## 1. Files

| File                                      | Description                                                                                        |
| :---------------------------------------- | :------------------------------------------------------------------------------------------------- |
| `client/net_client.h`                     | Public non-blocking C API for the Raylib GUI (safe to include with `raylib.h` on Windows).         |
| `client/net_client.c`                     | Non-blocking TCP client socket, framing, handshake, snapshot sync, send queue, and error handling. |
| `common/protocol.h` / `common/protocol.c` | Wire constants, message types, 16-color default palette, and big-endian encode/decode helpers.     |
| `common/net_compat.h`                     | Cross-platform Winsock2 / POSIX socket helpers (included only in networking `.c` files).           |

> All protocol message IDs and field codecs live in `common/protocol.h` and `common/protocol.c`. Deciding to adjust any message IDs, field sizes, or ports, only those two files need to be updated.

---

## 2. TCP Wire Protocol Used by the Client (Server Reference)

### Framing & Byte Order

- **Default TCP port:** `7777` (`PROTO_DEFAULT_TCP_PORT`)
- **Byte order:** All multi-byte integers (`uint16_t`, `uint32_t`) are **Big-Endian (network byte order)**.
- **Frame header (5 bytes):** Every TCP message starts with:

| Offset |     Size      | Field         | Type            | Description                                                   |
| :----: | :-----------: | :------------ | :-------------- | :------------------------------------------------------------ |
|  `0`   |    1 byte     | `msg_type`    | `uint8_t`       | Message type ID                                               |
|  `1`   |    4 bytes    | `payload_len` | `uint32_t` (BE) | Payload byte length (excludes the 5-byte header; max `1 MiB`) |
|  `5`   | `payload_len` | `payload`     | `uint8_t[]`     | Message body                                                  |

### Expected Connection Flow

1. Client opens TCP connection and immediately sends **`MSG_HELLO`**.
2. Server replies with **`MSG_WELCOME`** (assigning `client_id`, canvas size, cooldown, palette size).
3. Server sends **`MSG_CANVAS_SNAPSHOT`** (full current canvas state). Once received, the client transitions to `NET_STATE_CONNECTED`.
4. While connected:
   - Client sends **`MSG_PLACE_PIXEL`** whenever the user places a pixel.
   - If accepted, server sends **`MSG_PLACE_ACK`** (to the placing client with their new cooldown) and broadcasts **`MSG_PIXEL_UPDATE`** (to all connected clients).
   - If rejected (cooldown active, out of bounds, invalid color), server sends **`MSG_PLACE_REJECT`** to the placing client.

### Messages Sent by the Client (`Client -> Server`)

#### `MSG_HELLO` (`0x01`) — 1-byte payload

| Offset | Size | Field           | Type      | Description                            |
| :----: | :--: | :-------------- | :-------- | :------------------------------------- |
|  `0`   |  1   | `proto_version` | `uint8_t` | Protocol version (`PROTO_VERSION = 1`) |

#### `MSG_PLACE_PIXEL` (`0x02`) — 5-byte payload

| Offset | Size | Field   | Type            | Description                                   |
| :----: | :--: | :------ | :-------------- | :-------------------------------------------- |
|  `0`   |  2   | `x`     | `uint16_t` (BE) | Pixel X coordinate (`0 .. width - 1`)         |
|  `2`   |  2   | `y`     | `uint16_t` (BE) | Pixel Y coordinate (`0 .. height - 1`)        |
|  `4`   |  1   | `color` | `uint8_t`       | Palette color index (`0 .. palette_size - 1`) |

### Messages Expected from the Server (`Server -> Client`)

#### `MSG_WELCOME` (`0x81`) — 13-byte payload

| Offset | Size | Field           | Type            | Description                                |
| :----: | :--: | :-------------- | :-------------- | :----------------------------------------- |
|  `0`   |  4   | `client_id`     | `uint32_t` (BE) | Unique ID assigned by server               |
|  `4`   |  2   | `canvas_width`  | `uint16_t` (BE) | Canvas width in pixels (`> 0`)             |
|  `6`   |  2   | `canvas_height` | `uint16_t` (BE) | Canvas height in pixels (`> 0`)            |
|  `8`   |  4   | `cooldown_ms`   | `uint32_t` (BE) | Server cooldown duration in milliseconds   |
|  `12`  |  1   | `palette_size`  | `uint8_t`       | Number of valid palette colors (`1 .. 16`) |

#### `MSG_CANVAS_SNAPSHOT` (`0x82`) — `4 + width * height` bytes

| Offset |       Size       | Field    | Type            | Description                                       |
| :----: | :--------------: | :------- | :-------------- | :------------------------------------------------ |
|  `0`   |        2         | `width`  | `uint16_t` (BE) | Snapshot width (`> 0`)                            |
|  `2`   |        2         | `height` | `uint16_t` (BE) | Snapshot height (`> 0`)                           |
|  `4`   | `width * height` | `pixels` | `uint8_t[]`     | Row-major color indices (`index = y * width + x`) |

#### `MSG_PIXEL_UPDATE` (`0x83`) — 9-byte payload

| Offset | Size | Field                 | Type            | Description                     |
| :----: | :--: | :-------------------- | :-------------- | :------------------------------ |
|  `0`   |  2   | `x`                   | `uint16_t` (BE) | Updated pixel X coordinate      |
|  `2`   |  2   | `y`                   | `uint16_t` (BE) | Updated pixel Y coordinate      |
|  `4`   |  1   | `color`               | `uint8_t`       | New palette color index         |
|  `5`   |  4   | `placed_by_client_id` | `uint32_t` (BE) | Client ID that placed the pixel |

#### `MSG_PLACE_ACK` (`0x84`) — 4-byte payload

| Offset | Size | Field         | Type            | Description                                    |
| :----: | :--: | :------------ | :-------------- | :--------------------------------------------- |
|  `0`   |  4   | `cooldown_ms` | `uint32_t` (BE) | Active cooldown duration in ms for this client |

#### `MSG_PLACE_REJECT` (`0x85`) — 5-byte payload

| Offset | Size | Field          | Type            | Description                                                                    |
| :----: | :--: | :------------- | :-------------- | :----------------------------------------------------------------------------- |
|  `0`   |  1   | `reason`       | `uint8_t`       | `1` = cooldown, `2` = out of bounds, `3` = invalid color, `4` = protocol error |
|  `1`   |  4   | `remaining_ms` | `uint32_t` (BE) | Milliseconds left on cooldown (if `reason == 1`, else `0`)                     |

> **Server can reuse:** `common/protocol.h` and `common/protocol.c` provide `proto_encode_*` and `proto_decode_*` helpers for all messages above (`Makefile` compiles `common/*.c` into `bin/server` automatically).

---

## 3. GUI Integration Guide (Raylib Reference)

`client/net_client.h` is **non-blocking** and safe to `#include` alongside `"raylib.h"` (it never pulls in `<winsock2.h>` / `<windows.h>`).

### Key Functions

- `NetClient *net_client_create(void)` / `void net_client_destroy(NetClient *nc)` — lifecycle.
- `bool net_client_connect(NetClient *nc, const char *host, uint16_t port)` — starts a non-blocking TCP connection (can also be called again to reconnect).
- `void net_client_disconnect(NetClient *nc)` — closes the connection cleanly.
- `void net_client_poll(NetClient *nc, uint32_t dt_ms)` — call **once per frame**. Drives connecting, handshaking, sending, receiving, canvas updates, and the cooldown countdown without blocking Raylib.
- `bool net_client_send_pixel(NetClient *nc, uint16_t x, uint16_t y, uint8_t color)` — queues a pixel placement request.
- `const NetClientView *net_client_get_view(const NetClient *nc)` — read-only struct containing:
  - `state` (`NET_STATE_DISCONNECTED`, `CONNECTING`, `HANDSHAKING`, `SYNCING`, `CONNECTED`, `ERROR`)
  - `client_id`, `server_ip`, `tcp_port`
  - `canvas_width`, `canvas_height`, `canvas_pixels` (row-major `uint8_t` palette indices), `canvas_dirty`, `palette_size`
  - `cooldown_duration_ms`, `cooldown_remaining_ms` (counts down automatically every frame)
  - `status_message`, `last_error`
- `void net_client_clear_dirty(NetClient *nc)` — call after re-rendering/uploading the canvas texture.
- `bool net_client_get_pixel(const NetClient *nc, uint16_t x, uint16_t y, uint8_t *out_color)` — bounds-checked pixel read.
- `bool net_client_pop_event(NetClient *nc, NetEvent *out_event)` — optional discrete event queue (`NET_EVENT_CONNECTED`, `SNAPSHOT_RECEIVED`, `PIXEL_UPDATE`, `PLACE_ACK`, `PLACE_REJECT`, `DISCONNECTED`, `ERROR`).

### Default Palette (`PROTO_DEFAULT_PALETTE`)

Defined in `common/protocol.c` as 16 RGB triples (`ProtoColor { r, g, b }`):
`0` White, `1` Light Gray, `2` Dark Gray, `3` Black, `4` Pink, `5` Red, `6` Dark Red, `7` Brown, `8` Orange, `9` Yellow, `10` Lime, `11` Dark Green, `12` Cyan, `13` Blue, `14` Indigo, `15` Purple.
