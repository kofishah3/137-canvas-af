# Client Networking Guide (`client/net_client.h`)

This document describes the **TCP wire protocol**, **UDP autodiscovery protocol**, and **GUI C API** used by the **Client Networking** module. It is meant as a reference so server and GUI can see exactly what the client sends, expects to receive, and exposes.

> **Autodiscovery & Direct Connect:** Call `net_client_discover(nc, 0)` to automatically find the server on the LAN (no IP typing needed), or `net_client_connect(nc, host, port)` to connect directly to a known IP/port.

---

## 1. Files

| File                                      | Description                                                                                        |
| :---------------------------------------- | :------------------------------------------------------------------------------------------------- |
| `client/net_client.h`                     | Public non-blocking C API for the Raylib GUI (safe to include with `raylib.h` on Windows).         |
| `client/net_client.c`                     | Non-blocking TCP client socket, UDP autodiscovery, framing, handshake, snapshot sync, send queue, and error handling. |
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

## 3. UDP Server Autodiscovery Protocol (Server Reference)

Allows clients to locate the server on the LAN without typing an IP address.

- **Default UDP discovery port:** `7779` (`PROTO_DEFAULT_DISCOVERY_PORT`)
- **Behavior:** While in `NET_STATE_DISCOVERING`, the client sends a `DISCOVER_REQ` UDP datagram every `500 ms` (up to `10 s` timeout) to both `255.255.255.255:7779` (LAN broadcast) and `127.0.0.1:7779` (localhost testing).
- **What the server needs to do:** Listen on UDP port `7779`. When a valid `DISCOVER_REQ` arrives with matching `proto_version`, reply directly (unicast) to the sender's `sockaddr_in` with `DISCOVER_REPLY` containing the server's TCP port. The client reads the server IP from `recvfrom()` and automatically opens the TCP connection.

### `DISCOVER_REQ` (`Client -> Server Broadcast`) — 6 bytes

| Offset | Size | Field           | Type      | Description                              |
| :----: | :--: | :-------------- | :-------- | :--------------------------------------- |
|  `0`   |  4   | `magic`         | `char[4]` | ASCII `"CNVS"` (`0x43 0x4E 0x56 0x53`)   |
|  `4`   |  1   | `type`          | `uint8_t` | `DISCOVER_REQ` (`0x01`)                  |
|  `5`   |  1   | `proto_version` | `uint8_t` | Protocol version (`PROTO_VERSION = 1`)   |

### `DISCOVER_REPLY` (`Server -> Client Unicast`) — 8 bytes

| Offset | Size | Field           | Type            | Description                              |
| :----: | :--: | :-------------- | :-------------- | :--------------------------------------- |
|  `0`   |  4   | `magic`         | `char[4]`       | ASCII `"CNVS"` (`0x43 0x4E 0x56 0x53`)   |
|  `4`   |  1   | `type`          | `uint8_t`       | `DISCOVER_REPLY` (`0x02`)                |
|  `5`   |  1   | `proto_version` | `uint8_t`       | Protocol version (`PROTO_VERSION = 1`)   |
|  `6`   |  2   | `tcp_port`      | `uint16_t` (BE) | Server's TCP port (e.g., `7777`, `> 0`)  |

> **Server can reuse:** `proto_decode_discover_req()` and `proto_encode_discover_reply()` are ready to use in `common/protocol.h` / `common/protocol.c`.

---

## 4. UDP Live Cursor Protocol

Every player sees everyone's mouse position on the canvas. Positions are in **canvas pixels**, so zoom and pan don't matter.

- **Port:** send to the server's UDP port `7779`, at the **same IP the TCP connection uses** (`view->server_ip`). The server ignores updates from a different IP than the client's TCP connection.
- **Client to server:** send `CURSOR_UPDATE` right after `WELCOME`, then whenever the mouse moves over the canvas (at most every 50 ms), and at least once a second even if it didn't move. Off the canvas, send `x = y = 0xFFFF` (`PROTO_CURSOR_HIDDEN`). A cursor not updated for 3 s disappears.
- **Server to client:** `CURSOR_BATCH` lists every visible cursor, including your own (skip your `client_id`). It arrives on the same UDP socket the client sends from: up to every 50 ms while cursors move, and every 1 s anyway. Each batch is the full list, so a cursor missing from it is gone.
- **Helpers:** `proto_encode_cursor_update()` and `proto_decode_cursor_batch()` in `common/protocol.h`.

### `CURSOR_UPDATE` (`Client -> Server`) — 13 bytes

| Offset | Size | Field       | Type            | Description                                  |
| :----: | :--: | :---------- | :-------------- | :------------------------------------------- |
|  `0`   |  4   | `magic`     | `char[4]`       | ASCII `"CNVS"`                               |
|  `4`   |  1   | `type`      | `uint8_t`       | `CURSOR_UPDATE` (`0x03`)                     |
|  `5`   |  4   | `client_id` | `uint32_t` (BE) | ID from `WELCOME`                            |
|  `9`   |  2   | `x`         | `uint16_t` (BE) | Canvas column, or `0xFFFF` to hide           |
|  `11`  |  2   | `y`         | `uint16_t` (BE) | Canvas row, or `0xFFFF` to hide              |

### `CURSOR_BATCH` (`Server -> Client`) — 6 + 8 × count bytes

| Offset | Size | Field     | Type      | Description                                        |
| :----: | :--: | :-------- | :-------- | :------------------------------------------------- |
|  `0`   |  4   | `magic`   | `char[4]` | ASCII `"CNVS"`                                     |
|  `4`   |  1   | `type`    | `uint8_t` | `CURSOR_BATCH` (`0x04`)                            |
|  `5`   |  1   | `count`   | `uint8_t` | Number of cursors (`0`–`64`)                       |
|  `6`   |  8×n | `cursors` | entries   | Each: `client_id` (u32 BE), `x` (u16 BE), `y` (u16 BE) |

---

## 5. GUI Integration Guide (Raylib Reference)

`client/net_client.h` is **non-blocking** and safe to `#include` alongside `"raylib.h"` (it never pulls in `<winsock2.h>` / `<windows.h>`).

### Key Functions

- `NetClient *net_client_create(void)` / `void net_client_destroy(NetClient *nc)` — lifecycle.
- `bool net_client_discover(NetClient *nc, uint16_t discovery_port)` — starts non-blocking UDP server autodiscovery (pass `0` to use default port `7779`) and automatically connects over TCP once a server replies.
- `bool net_client_connect(NetClient *nc, const char *host, uint16_t port)` — starts a non-blocking TCP connection directly to `host:port` (can also be called again to reconnect).
- `void net_client_disconnect(NetClient *nc)` — closes the connection (or cancels discovery) cleanly.
- `void net_client_poll(NetClient *nc, uint32_t dt_ms)` — call **once per frame**. Drives discovery, connecting, handshaking, sending, receiving, canvas updates, and the cooldown countdown without blocking Raylib.
- `bool net_client_send_pixel(NetClient *nc, uint16_t x, uint16_t y, uint8_t color)` — queues a pixel placement request.
- `void net_client_set_cursor(NetClient *nc, bool on_canvas, uint16_t x, uint16_t y)` — call **once per frame** with the mouse position in canvas pixels (`on_canvas = false` when the mouse is off the canvas). `net_client` decides when to send it: right after `WELCOME`, on movement at most every 50 ms, at least once a second, and once hidden when the mouse leaves the canvas.
- `size_t net_client_get_cursors(const NetClient *nc, ProtoCursor *out, size_t out_cap)` — copies everyone else's cursors from the latest `CURSOR_BATCH` (your own is left out) and returns how many. `PROTO_CURSOR_BATCH_MAX` is enough room. Empty while disconnected.
- `const NetClientView *net_client_get_view(const NetClient *nc)` — read-only struct containing:
  - `state` (`NET_STATE_DISCONNECTED`, `DISCOVERING`, `CONNECTING`, `HANDSHAKING`, `SYNCING`, `CONNECTED`, `ERROR`)
  - `client_id`, `server_ip`, `tcp_port`
  - `canvas_width`, `canvas_height`, `canvas_pixels` (row-major `uint8_t` palette indices), `canvas_dirty`, `palette_size`
  - `cooldown_duration_ms`, `cooldown_remaining_ms` (counts down automatically every frame)
  - `status_message`, `last_error`
- `void net_client_clear_dirty(NetClient *nc)` — call after re-rendering/uploading the canvas texture.
- `bool net_client_get_pixel(const NetClient *nc, uint16_t x, uint16_t y, uint8_t *out_color)` — bounds-checked pixel read.
- `bool net_client_pop_event(NetClient *nc, NetEvent *out_event)` — optional discrete event queue (`NET_EVENT_SERVER_FOUND`, `CONNECTED`, `SNAPSHOT_RECEIVED`, `PIXEL_UPDATE`, `PLACE_ACK`, `PLACE_REJECT`, `DISCONNECTED`, `ERROR`).

### Default Palette (`PROTO_DEFAULT_PALETTE`)

Defined in `common/protocol.c` as 16 RGB triples (`ProtoColor { r, g, b }`):
`0` White, `1` Light Gray, `2` Dark Gray, `3` Black, `4` Pink, `5` Red, `6` Dark Red, `7` Brown, `8` Orange, `9` Yellow, `10` Lime, `11` Dark Green, `12` Cyan, `13` Blue, `14` Indigo, `15` Purple.
