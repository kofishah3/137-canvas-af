# Server Networking Guide (`server/net_server.h`)

This document describes how the **server networking** module works: the sockets it opens, how it serves many clients at once, how it turns the TCP byte stream into messages, and how clients find it on the LAN. The message formats themselves are in [CLIENT_NETWORKING.md](CLIENT_NETWORKING.md).

---

## 1. Files

| File                    | Description                                                                                       |
| :---------------------- | :------------------------------------------------------------------------------------------------ |
| `server/net_server.h`   | Public API: create, poll, destroy.                                                                |
| `server/net_server.c`   | TCP listener, `select()` loop, per-client buffers, framing, disconnects, UDP discovery replies.   |
| `server/main.c`         | Reads `-c cooldown_ms`, `-p pixel_budget`, `-f canvas_file` and `-a admin_pin`, loads the saved canvas, calls `net_server_poll()` until Ctrl+C, saves the canvas every 5 s and on exit. |
| `server/game.c`         | Canvas, cooldowns, validation and broadcasts (Canvas State & Server Logic). Has no sockets.       |

`net_server.c` owns the sockets and `game.c` owns the rules. They meet in two places:

- `net_server.c` calls `game_on_connect()`, `game_on_message()` and `game_on_disconnect()`.
- `game.c` calls `server_send()` (passed to `game_init()`) whenever it wants to send bytes to a client.

---

## 2. Sockets

| Socket        | Type | Port   | Purpose                                                     |
| :------------ | :--- | :----- | :---------------------------------------------------------- |
| `listen_sock` | TCP  | `7777` | Joining, canvas snapshot, placing pixels, pixel updates     |
| `disc_sock`   | UDP  | `7779` | Answers discovery broadcasts, receives and sends live cursors |
| one per client| TCP  | `7777` | Created by `accept()`, one for each connected player        |

Both listening sockets bind to `INADDR_ANY`, so the server answers on every network interface (Wi-Fi, Ethernet, localhost). All sockets are **non-blocking**, so a slow client never freezes the server.

If UDP port `7779` is taken, the server still runs, but clients can't discover it and there are no live cursors.

---

## 3. Main Loop (`net_server_poll`)

One thread serves every client. Each call to `net_server_poll()`:

1. Puts the listener, the discovery socket and every client socket in a read set. Clients with queued output also go in a write set.
2. Calls `select()`, which sleeps until a socket is ready or the timeout passes (at most 50 ms, so cursors go out on time).
3. Reads from ready clients, accepts new clients, answers discovery requests, receives cursor updates.
4. Sends the cursor list if it is due (see section 7), then everything queued during this pass.
5. Closes clients that were marked for dropping.

On Windows, `FD_SETSIZE` is raised to `128` because Winsock's `select()` only watches 64 sockets by default and we need 64 clients plus 2.

---

## 4. Connection Lifecycle

```
client                         server
  | --- TCP SYN / SYN-ACK / ACK --> |  (done by the OS before accept() returns)
  | ------- MSG_HELLO ------------> |  accept_clients(): slot assigned, game_on_connect()
  | <------ MSG_WELCOME ----------- |  game.c assigns the client ID
  | <------ MSG_CANVAS_SNAPSHOT --- |  full canvas (~64 KB at 256x256)
  | ------- MSG_PLACE_PIXEL ------> |
  | <------ MSG_PLACE_ACK --------- |  or MSG_PLACE_REJECT
  | <------ MSG_PIXEL_UPDATE ------ |  sent to every joined client
  | ------- FIN / reset ----------> |  conn_close(): game_on_disconnect(), socket closed
```

- **Accept:** the first free slot is used (up to `MAX_CLIENTS = 64`). A 65th client is closed right away. `TCP_NODELAY` is turned on so small pixel messages are sent immediately instead of being batched (Nagle's algorithm).
- **Disconnect:** `recv()` returning `0` (clean close) or an error (reset, lost connection) marks the client for dropping. It is closed at the end of the pass and its slot is free for the next player.
- **Budget survives reconnecting:** when a player leaves, `game.c` remembers their pixel budget under their name (capitals ignored). Joining again with the same name gets the same budget back, so quitting and rejoining doesn't skip the wait, and a new name on the same laptop starts with a full budget. Clients that send no name are remembered by IP address instead.
- **Names:** two players can't use the same name at once; the second gets `MSG_NAME_TAKEN` and can try another. Everyone is told when a player joins or leaves (`MSG_PLAYER_JOINED` / `MSG_PLAYER_LEFT`).
- **Admin settings:** with `-a PIN`, a client that sends the right PIN in `MSG_ADMIN` can change the pixel budget and refill time, or clear the canvas, while the server runs. New rules give everyone a full budget and forget remembered budgets. A cleared canvas is sent to everyone and saved at the next save. Without `-a` every admin request is answered "off". Five wrong PINs in a row disconnect that client; a right PIN resets the count.

---

## 5. Framing (TCP is a Byte Stream)

One `recv()` can return half a message or several messages glued together. Each client has:

| Buffer | Size              | Purpose                                                                 |
| :----- | :---------------- | :---------------------------------------------------------------------- |
| `rx`   | `4096` bytes      | Bytes received but not yet processed                                    |
| `tx`   | grows, max `4 MB` | Bytes queued for the client that `send()` has not accepted yet          |

`process_frames()` reads the 5-byte header (`type`, `payload_len`) and:

- waits for more bytes if the header or payload is incomplete,
- drops the client if `payload_len > 64` (clients only send 1-byte and 5-byte payloads),
- otherwise passes the complete message to `game_on_message()`, and drops the client if that returns `false` (bad `HELLO` or unknown message type).

`server_send()` only appends to `tx`. `conn_flush()` later writes as much as the socket accepts and keeps the rest for the next pass. Sending is deferred so a failed send never closes a socket while `game.c` is in the middle of a broadcast. A client with more than `4 MB` waiting is dropped as too slow.

---

## 6. UDP Discovery

1. The client broadcasts `DISCOVER_REQ` to `255.255.255.255:7779` (and `127.0.0.1:7779`) every 500 ms.
2. `answer_discovery()` ignores anything without the `"CNVS"` magic, the `DISCOVER_REQ` type and a matching `proto_version`.
3. It replies **unicast** to the sender with `DISCOVER_REPLY` carrying the TCP port (`7777`).
4. The client takes the server's IP from the reply's source address and connects over TCP.

This works like ARP: a broadcast question to everyone, a unicast answer from the one machine that matches. Routers don't forward broadcasts, so discovery only works when everyone is on the same LAN.

---

## 7. Live Cursors (UDP)

Cursors use UDP because losing one position doesn't matter: the next one replaces it. Packet formats are in [CLIENT_NETWORKING.md](CLIENT_NETWORKING.md) section 4.

1. Clients send `CURSOR_UPDATE` (their client ID and cursor position in canvas pixels) to port `7779`.
2. `game_on_cursor()` ignores updates from unknown client IDs, from a different IP than that client's TCP connection, or outside the canvas. `x = y = 0xFFFF` hides the cursor.
3. The server remembers the address each client's updates come from and sends `CURSOR_BATCH`, the list of every visible cursor, back to it.
4. A batch goes out at most every 50 ms when something changed, and every 1 s anyway, so a lost packet is fixed within a second.
5. A cursor disappears when its client leaves, hides it, or sends nothing for 3 s.

---

## 8. Running

```
make server
./bin/server            # 5000 ms cooldown
./bin/server -c 2000    # 2000 ms cooldown
./bin/server -p 10      # up to 10 pixels at once, one back every cooldown
./bin/server -f my.bin  # save the canvas to my.bin instead of canvas.bin
./bin/server -a 2468    # turn on the admin settings with PIN 2468 (4 to 8 digits)
```

The canvas is saved to `canvas.bin` (8-byte header `CNVS` + width + height, then one byte per pixel). It is written only when a pixel changed since the last save, every 5 seconds and on Ctrl+C. Each save writes `canvas.bin.tmp` first and then swaps it in over `canvas.bin` in one step, so a crash mid-save leaves either the old file or the new one, never neither. On start, a missing file means a blank canvas; a damaged file, or one saved at a different size, is ignored and replaced at the next save.

The server prints one line per event:

```
[16:42:18] discovery request from 192.168.1.11:65475
[16:42:18] 192.168.1.11:57927 connected (1 online)
[16:42:18] 192.168.1.11:57927 joined as client #1
[16:43:03] client #1 placed color 3 at (64, 47)
[16:43:05] client #1 rejected: cooldown active
[16:49:17] client #1 left: closed the connection (0 online)
```

On Windows, allow the server through the firewall on **private networks** the first time it runs, or other machines won't find it.
