#include <stdio.h>
#include <string.h>

#include "../common/protocol.h"
#include "../server/canvas.h"
#include "../server/game.h"

#define MAX_SENT 32
#define TEST_IP 0x0100007Fu
#define OTHER_IP 0x0201A8C0u
#define TEST_CANVAS_FILE "test_canvas.bin"

typedef struct
{
    int slot;
    uint8_t type;
    uint8_t payload[32];
    size_t payload_len;
} Sent;

typedef struct
{
    Sent msgs[MAX_SENT];
    int count;
} Outbox;

static int failures = 0;

#define CHECK(cond)                                                     \
    do                                                                  \
    {                                                                   \
        if (!(cond))                                                    \
        {                                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            failures++;                                                 \
        }                                                               \
    } while (0)

static void capture_send(void *net_ctx, int slot, const uint8_t *data, size_t len)
{
    Outbox *out = net_ctx;
    ProtoFrameHeader hdr;
    if (out->count >= MAX_SENT || !proto_decode_header(data, len, &hdr))
    {
        return;
    }
    Sent *s = &out->msgs[out->count++];
    s->slot = slot;
    s->type = hdr.type;
    s->payload_len = len - PROTO_HEADER_SIZE;
    memcpy(s->payload, data + PROTO_HEADER_SIZE,
           s->payload_len < sizeof(s->payload) ? s->payload_len : sizeof(s->payload));
}

static bool send_hello_as(Game *g, int slot, uint8_t version, const char *name)
{
    uint8_t buf[PROTO_HEADER_SIZE + PROTO_HELLO_MAX_PAYLOAD_SIZE];
    ProtoHello h = {.proto_version = version};
    snprintf(h.name, sizeof(h.name), "%s", name);
    size_t n = proto_encode_hello(buf, sizeof(buf), &h);
    return game_on_message(g, slot, MSG_HELLO, buf + PROTO_HEADER_SIZE, n - PROTO_HEADER_SIZE, 0);
}

static bool send_hello(Game *g, int slot, uint8_t version)
{
    return send_hello_as(g, slot, version, "");
}

static bool send_place(Game *g, int slot, uint16_t x, uint16_t y, uint8_t color, uint64_t now)
{
    uint8_t buf[16];
    ProtoPlacePixel p = {x, y, color};
    size_t n = proto_encode_place_pixel(buf, sizeof(buf), &p);
    return game_on_message(g, slot, MSG_PLACE_PIXEL, buf + PROTO_HEADER_SIZE, n - PROTO_HEADER_SIZE, now);
}

static uint8_t last_reject_reason(const Outbox *out)
{
    for (int i = out->count - 1; i >= 0; i--)
    {
        if (out->msgs[i].type == MSG_PLACE_REJECT)
        {
            return out->msgs[i].payload[0];
        }
    }
    return 0;
}

static void test_canvas(void)
{
    Canvas c;
    CHECK(!canvas_init(&c, 0, 10));
    CHECK(canvas_init(&c, 4, 3));
    CHECK(canvas_get(&c, 3, 2) == 0);
    CHECK(canvas_in_bounds(&c, 3, 2));
    CHECK(!canvas_in_bounds(&c, 4, 0));
    CHECK(!canvas_in_bounds(&c, 0, 3));
    canvas_set(&c, 3, 2, 7);
    CHECK(canvas_get(&c, 3, 2) == 7);
    CHECK(c.pixels[2 * 4 + 3] == 7);
    canvas_free(&c);
    CHECK(c.pixels == NULL);
}

static void test_init_limits(void)
{
    Game g;
    CHECK(!game_init(&g, 2048, 2048, 1000, NULL, NULL));
    CHECK(!game_init(&g, 0, 16, 1000, NULL, NULL));
    CHECK(game_init(&g, 1024, 1023, 1000, NULL, NULL));
    game_free(&g);
}

static void test_handshake(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));
    game_on_connect(&g, 0, TEST_IP);

    CHECK(!send_hello(&g, 0, PROTO_VERSION + 1));
    CHECK(out.count == 0);

    CHECK(send_hello(&g, 0, PROTO_VERSION));
    CHECK(out.count == 4);
    CHECK(out.msgs[0].type == MSG_WELCOME && out.msgs[0].slot == 0);
    CHECK(out.msgs[2].type == MSG_BUDGET);
    CHECK(out.msgs[3].type == MSG_PLAYER_JOINED);
    ProtoWelcome w;
    CHECK(proto_decode_welcome(out.msgs[0].payload, out.msgs[0].payload_len, &w));
    CHECK(w.client_id == 1 && w.canvas_width == 16 && w.canvas_height == 8);
    CHECK(w.cooldown_ms == 5000 && w.palette_size == PROTO_PALETTE_MAX);
    CHECK(out.msgs[1].type == MSG_CANVAS_SNAPSHOT);
    CHECK(out.msgs[1].payload_len == PROTO_SNAPSHOT_HEADER_SIZE + 16 * 8);

    CHECK(!send_hello(&g, 0, PROTO_VERSION));

    game_on_connect(&g, 1, TEST_IP);
    out.count = 0;
    CHECK(send_hello(&g, 1, PROTO_VERSION));
    CHECK(proto_decode_welcome(out.msgs[0].payload, out.msgs[0].payload_len, &w));
    CHECK(w.client_id == 2);

    CHECK(!game_on_message(&g, 0, MSG_WELCOME, NULL, 0, 0));
    CHECK(!game_on_message(&g, 5, MSG_HELLO, NULL, 0, 0));
    CHECK(!game_on_message(&g, -1, MSG_HELLO, NULL, 0, 0));
    CHECK(!game_on_message(&g, MAX_CLIENTS, MSG_HELLO, NULL, 0, 0));
    game_free(&g);
}

static void test_placement(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));
    game_on_connect(&g, 0, TEST_IP);
    game_on_connect(&g, 1, TEST_IP);
    game_on_connect(&g, 2, TEST_IP);

    CHECK(send_place(&g, 0, 1, 1, 3, 0));
    CHECK(last_reject_reason(&out) == REJECT_PROTOCOL_ERROR);

    send_hello(&g, 0, PROTO_VERSION);
    send_hello(&g, 1, PROTO_VERSION);
    out.count = 0;

    CHECK(send_place(&g, 0, 16, 0, 3, 0));
    CHECK(last_reject_reason(&out) == REJECT_OUT_OF_BOUNDS);
    CHECK(send_place(&g, 0, 0, 8, 3, 0));
    CHECK(last_reject_reason(&out) == REJECT_OUT_OF_BOUNDS);
    CHECK(send_place(&g, 0, 0, 0, PROTO_PALETTE_MAX, 0));
    CHECK(last_reject_reason(&out) == REJECT_INVALID_COLOR);
    CHECK(game_on_message(&g, 0, MSG_PLACE_PIXEL, (const uint8_t *)"\0\0", 2, 0));
    CHECK(last_reject_reason(&out) == REJECT_PROTOCOL_ERROR);

    out.count = 0;
    CHECK(send_place(&g, 0, 15, 7, 5, 1000));
    CHECK(canvas_get(&g.canvas, 15, 7) == 5);
    CHECK(out.count == 4);
    CHECK(out.msgs[0].type == MSG_PLACE_ACK && out.msgs[0].slot == 0);
    CHECK(out.msgs[1].type == MSG_BUDGET && out.msgs[1].slot == 0);
    CHECK(out.msgs[2].type == MSG_PIXEL_UPDATE && out.msgs[2].slot == 0);
    CHECK(out.msgs[3].type == MSG_PIXEL_UPDATE && out.msgs[3].slot == 1);
    ProtoPixelUpdate upd;
    CHECK(proto_decode_pixel_update(out.msgs[2].payload, out.msgs[2].payload_len, &upd));
    CHECK(upd.x == 15 && upd.y == 7 && upd.color == 5 && upd.placed_by_client_id == 1);

    out.count = 0;
    CHECK(send_place(&g, 0, 0, 0, 1, 3000));
    CHECK(out.count == 2 && last_reject_reason(&out) == REJECT_COOLDOWN);
    ProtoPlaceReject rej;
    CHECK(proto_decode_place_reject(out.msgs[0].payload, out.msgs[0].payload_len, &rej));
    CHECK(rej.remaining_ms == 3000);
    CHECK(canvas_get(&g.canvas, 0, 0) == 0);

    out.count = 0;
    CHECK(send_place(&g, 1, 0, 0, 2, 3000));
    CHECK(out.count == 4 && out.msgs[0].type == MSG_PLACE_ACK);

    out.count = 0;
    CHECK(send_place(&g, 0, 0, 0, 1, 6000));
    CHECK(out.count == 4 && out.msgs[0].type == MSG_PLACE_ACK);
    CHECK(canvas_get(&g.canvas, 0, 0) == 1);

    game_on_disconnect(&g, 1);
    out.count = 0;
    CHECK(send_place(&g, 0, 2, 2, 4, 20000));
    CHECK(out.count == 3);
    CHECK(!game_on_message(&g, 1, MSG_HELLO, NULL, 0, 0));

    game_on_connect(&g, 1, TEST_IP);
    send_hello(&g, 1, PROTO_VERSION);
    out.count = 0;
    CHECK(send_place(&g, 1, 3, 3, 4, 20000));
    CHECK(out.msgs[0].type == MSG_PLACE_ACK);
    game_free(&g);
}

static void join(Game *g, int slot, uint32_t ip)
{
    game_on_connect(g, slot, ip);
    send_hello(g, slot, PROTO_VERSION);
}

static void test_reconnect_keeps_cooldown(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));

    join(&g, 0, TEST_IP);
    CHECK(send_place(&g, 0, 0, 0, 1, 1000));
    game_on_disconnect(&g, 0);

    join(&g, 0, TEST_IP);
    out.count = 0;
    CHECK(send_place(&g, 0, 1, 1, 2, 2000));
    CHECK(out.count == 2 && last_reject_reason(&out) == REJECT_COOLDOWN);
    ProtoPlaceReject rej;
    CHECK(proto_decode_place_reject(out.msgs[0].payload, out.msgs[0].payload_len, &rej));
    CHECK(rej.remaining_ms == 4000);
    CHECK(canvas_get(&g.canvas, 1, 1) == 0);

    join(&g, 1, TEST_IP);
    out.count = 0;
    CHECK(send_place(&g, 1, 1, 1, 2, 2000));
    CHECK(last_reject_reason(&out) == REJECT_COOLDOWN);

    out.count = 0;
    CHECK(send_place(&g, 0, 1, 1, 2, 6000));
    CHECK(out.msgs[0].type == MSG_PLACE_ACK);
    game_free(&g);
}

static void test_reconnect_after_cooldown_ends(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));

    join(&g, 0, TEST_IP);
    CHECK(send_place(&g, 0, 0, 0, 1, 1000));
    game_on_disconnect(&g, 0);

    join(&g, 0, TEST_IP);
    out.count = 0;
    CHECK(send_place(&g, 0, 1, 1, 2, 7000));
    CHECK(out.msgs[0].type == MSG_PLACE_ACK);
    game_free(&g);
}

static void test_cooldown_is_per_ip(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));

    join(&g, 0, TEST_IP);
    CHECK(send_place(&g, 0, 0, 0, 1, 1000));
    game_on_disconnect(&g, 0);

    join(&g, 0, OTHER_IP);
    out.count = 0;
    CHECK(send_place(&g, 0, 1, 1, 2, 2000));
    CHECK(out.msgs[0].type == MSG_PLACE_ACK);
    game_free(&g);
}

static void test_clients_on_one_ip_have_separate_cooldowns(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));

    join(&g, 0, TEST_IP);
    join(&g, 1, TEST_IP);
    CHECK(send_place(&g, 0, 0, 0, 1, 1000));
    out.count = 0;
    CHECK(send_place(&g, 1, 1, 1, 2, 1000));
    CHECK(out.msgs[0].type == MSG_PLACE_ACK);
    game_free(&g);
}

static void test_leaving_without_placing_sets_no_cooldown(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));

    join(&g, 0, TEST_IP);
    game_on_disconnect(&g, 0);

    join(&g, 0, TEST_IP);
    out.count = 0;
    CHECK(send_place(&g, 0, 0, 0, 1, 0));
    CHECK(out.msgs[0].type == MSG_PLACE_ACK);
    game_free(&g);
}

static void test_full_cooldown_memory_forgets_soonest(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));

    for (uint32_t ip = 1; ip <= MAX_CLIENTS + 1; ip++)
    {
        out.count = 0;
        join(&g, 0, ip);
        CHECK(send_place(&g, 0, 0, 0, 1, ip));
        game_on_disconnect(&g, 0);
    }

    join(&g, 0, 1);
    out.count = 0;
    CHECK(send_place(&g, 0, 0, 0, 1, 100));
    CHECK(out.msgs[0].type == MSG_PLACE_ACK);

    join(&g, 1, MAX_CLIENTS + 1);
    out.count = 0;
    CHECK(send_place(&g, 1, 0, 0, 1, 100));
    CHECK(last_reject_reason(&out) == REJECT_COOLDOWN);
    game_free(&g);
}

static bool file_exists(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
    {
        return false;
    }
    fclose(file);
    return true;
}

static void write_file(const char *path, const uint8_t *data, size_t len)
{
    FILE *file = fopen(path, "wb");
    fwrite(data, 1, len, file);
    fclose(file);
}

static void test_canvas_save_and_load(void)
{
    Canvas saved;
    Canvas loaded;
    CHECK(canvas_init(&saved, 4, 3));
    CHECK(canvas_init(&loaded, 4, 3));
    canvas_set(&saved, 0, 0, 5);
    canvas_set(&saved, 3, 2, 15);

    CHECK(canvas_save(&saved, TEST_CANVAS_FILE));
    CHECK(!file_exists(TEST_CANVAS_FILE ".tmp"));
    CHECK(canvas_load(&loaded, TEST_CANVAS_FILE, PROTO_PALETTE_MAX) == CANVAS_LOADED);
    CHECK(memcmp(saved.pixels, loaded.pixels, canvas_pixel_count(&saved)) == 0);

    canvas_set(&saved, 1, 1, 9);
    CHECK(canvas_save(&saved, TEST_CANVAS_FILE));
    CHECK(canvas_load(&loaded, TEST_CANVAS_FILE, PROTO_PALETTE_MAX) == CANVAS_LOADED);
    CHECK(canvas_get(&loaded, 1, 1) == 9);

    remove(TEST_CANVAS_FILE);
    canvas_free(&saved);
    canvas_free(&loaded);
}

static void test_canvas_load_rejects_bad_files(void)
{
    Canvas c;
    Canvas other_size;
    CHECK(canvas_init(&c, 4, 3));
    CHECK(canvas_init(&other_size, 3, 4));

    remove(TEST_CANVAS_FILE);
    CHECK(canvas_load(&c, TEST_CANVAS_FILE, PROTO_PALETTE_MAX) == CANVAS_FILE_MISSING);

    CHECK(canvas_save(&other_size, TEST_CANVAS_FILE));
    CHECK(canvas_load(&c, TEST_CANVAS_FILE, PROTO_PALETTE_MAX) == CANVAS_FILE_INVALID);

    canvas_set(&c, 2, 2, 20);
    CHECK(canvas_save(&c, TEST_CANVAS_FILE));
    canvas_set(&c, 2, 2, 0);
    CHECK(canvas_load(&c, TEST_CANVAS_FILE, PROTO_PALETTE_MAX) == CANVAS_FILE_INVALID);
    CHECK(canvas_get(&c, 2, 2) == 0);

    const uint8_t too_short[] = {'C', 'N', 'V', 'S', 0, 4, 0, 3, 1, 1};
    write_file(TEST_CANVAS_FILE, too_short, sizeof(too_short));
    CHECK(canvas_load(&c, TEST_CANVAS_FILE, PROTO_PALETTE_MAX) == CANVAS_FILE_INVALID);
    CHECK(canvas_get(&c, 0, 0) == 0);

    const uint8_t not_a_canvas[] = "hello, this is not a canvas";
    write_file(TEST_CANVAS_FILE, not_a_canvas, sizeof(not_a_canvas));
    CHECK(canvas_load(&c, TEST_CANVAS_FILE, PROTO_PALETTE_MAX) == CANVAS_FILE_INVALID);

    remove(TEST_CANVAS_FILE);
    canvas_free(&c);
    canvas_free(&other_size);
}

static void test_game_saves_only_after_changes(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));
    remove(TEST_CANVAS_FILE);

    CHECK(game_save_canvas(&g, TEST_CANVAS_FILE));
    CHECK(!file_exists(TEST_CANVAS_FILE));

    join(&g, 0, TEST_IP);
    CHECK(send_place(&g, 0, 5, 6, 7, 0));
    CHECK(game_save_canvas(&g, TEST_CANVAS_FILE));
    CHECK(file_exists(TEST_CANVAS_FILE));

    remove(TEST_CANVAS_FILE);
    CHECK(game_save_canvas(&g, TEST_CANVAS_FILE));
    CHECK(!file_exists(TEST_CANVAS_FILE));
    game_free(&g);
}

static void test_game_restores_saved_canvas(void)
{
    Game before;
    Game after;
    Outbox out = {0};
    CHECK(game_init(&before, 16, 8, 5000, capture_send, &out));
    CHECK(game_init(&after, 16, 8, 5000, capture_send, &out));

    join(&before, 0, TEST_IP);
    CHECK(send_place(&before, 0, 5, 6, 7, 0));
    CHECK(game_save_canvas(&before, TEST_CANVAS_FILE));

    CHECK(game_load_canvas(&after, TEST_CANVAS_FILE) == CANVAS_LOADED);
    CHECK(canvas_get(&after.canvas, 5, 6) == 7);
    CHECK(game_save_canvas(&after, TEST_CANVAS_FILE ".unused"));
    CHECK(!file_exists(TEST_CANVAS_FILE ".unused"));

    remove(TEST_CANVAS_FILE);
    game_free(&before);
    game_free(&after);
}

static void test_cursor_packets(void)
{
    uint8_t buf[PROTO_CURSOR_BATCH_MAX_SIZE];
    ProtoCursor sent = {7, 120, 45};
    ProtoCursor got;

    CHECK(proto_encode_cursor_update(buf, sizeof(buf), &sent) == PROTO_CURSOR_UPDATE_SIZE);
    CHECK(proto_decode_cursor_update(buf, PROTO_CURSOR_UPDATE_SIZE, &got));
    CHECK(got.client_id == 7 && got.x == 120 && got.y == 45);
    CHECK(!proto_decode_cursor_update(buf, PROTO_CURSOR_UPDATE_SIZE - 1, &got));

    ProtoDiscoverReq req;
    CHECK(!proto_decode_discover_req(buf, PROTO_CURSOR_UPDATE_SIZE, &req));

    ProtoCursor batch[2] = {{1, 0, 0}, {2, 255, 255}};
    ProtoCursor received[PROTO_CURSOR_BATCH_MAX];
    size_t count = 0;
    size_t len = proto_encode_cursor_batch(buf, sizeof(buf), batch, 2);
    CHECK(len == PROTO_CURSOR_BATCH_HEADER_SIZE + 2 * PROTO_CURSOR_ENTRY_SIZE);
    CHECK(proto_decode_cursor_batch(buf, len, received, PROTO_CURSOR_BATCH_MAX, &count));
    CHECK(count == 2 && received[1].client_id == 2 && received[1].x == 255);
    CHECK(!proto_decode_cursor_batch(buf, len - 1, received, PROTO_CURSOR_BATCH_MAX, &count));
    CHECK(!proto_decode_cursor_batch(buf, len, received, 1, &count));
    CHECK(!proto_decode_cursor_update(buf, len, &got));

    CHECK(proto_encode_cursor_batch(buf, sizeof(buf), NULL, 0) == PROTO_CURSOR_BATCH_HEADER_SIZE);
    CHECK(proto_decode_cursor_batch(buf, PROTO_CURSOR_BATCH_HEADER_SIZE, received,
                                    PROTO_CURSOR_BATCH_MAX, &count));
    CHECK(count == 0);
}

static size_t visible_cursors(const Game *g, ProtoCursor *out)
{
    uint8_t buf[PROTO_CURSOR_BATCH_MAX_SIZE];
    size_t count = 0;
    size_t len = game_encode_cursors(g, buf, sizeof(buf));
    CHECK(proto_decode_cursor_batch(buf, len, out, PROTO_CURSOR_BATCH_MAX, &count));
    return count;
}

static void test_cursor_moves(void)
{
    Game g;
    Outbox out = {0};
    ProtoCursor shown[PROTO_CURSOR_BATCH_MAX];
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));
    join(&g, 3, TEST_IP);
    uint32_t id = g.clients[3].id;

    uint32_t version = g.cursor_version;
    ProtoCursor cursor = {id, 4, 5};
    CHECK(game_on_cursor(&g, &cursor, TEST_IP, 0) == 3);
    CHECK(g.cursor_version != version);
    CHECK(visible_cursors(&g, shown) == 1);
    CHECK(shown[0].client_id == id && shown[0].x == 4 && shown[0].y == 5);

    version = g.cursor_version;
    CHECK(game_on_cursor(&g, &cursor, TEST_IP, 100) == 3);
    CHECK(g.cursor_version == version);

    cursor.x = PROTO_CURSOR_HIDDEN;
    cursor.y = PROTO_CURSOR_HIDDEN;
    CHECK(game_on_cursor(&g, &cursor, TEST_IP, 200) == 3);
    CHECK(g.cursor_version != version);
    CHECK(visible_cursors(&g, shown) == 0);
    game_free(&g);
}

static void test_cursor_rejects_bad_updates(void)
{
    Game g;
    Outbox out = {0};
    ProtoCursor shown[PROTO_CURSOR_BATCH_MAX];
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));
    join(&g, 0, TEST_IP);
    uint32_t id = g.clients[0].id;

    ProtoCursor unknown_client = {id + 100, 1, 1};
    CHECK(game_on_cursor(&g, &unknown_client, TEST_IP, 0) == -1);

    ProtoCursor from_elsewhere = {id, 1, 1};
    CHECK(game_on_cursor(&g, &from_elsewhere, OTHER_IP, 0) == -1);

    ProtoCursor off_canvas = {id, 16, 0};
    CHECK(game_on_cursor(&g, &off_canvas, TEST_IP, 0) == -1);

    game_on_connect(&g, 1, TEST_IP);
    ProtoCursor not_joined = {0, 1, 1};
    CHECK(game_on_cursor(&g, &not_joined, TEST_IP, 0) == -1);

    CHECK(visible_cursors(&g, shown) == 0);
    game_free(&g);
}

static void test_cursor_disappears(void)
{
    Game g;
    Outbox out = {0};
    ProtoCursor shown[PROTO_CURSOR_BATCH_MAX];
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));
    join(&g, 0, TEST_IP);
    join(&g, 1, OTHER_IP);
    ProtoCursor first = {g.clients[0].id, 1, 1};
    ProtoCursor second = {g.clients[1].id, 2, 2};
    game_on_cursor(&g, &first, TEST_IP, 0);
    game_on_cursor(&g, &second, OTHER_IP, 2000);

    uint32_t version = g.cursor_version;
    game_hide_idle_cursors(&g, GAME_CURSOR_TIMEOUT_MS - 1);
    CHECK(g.cursor_version == version);
    CHECK(visible_cursors(&g, shown) == 2);

    game_hide_idle_cursors(&g, GAME_CURSOR_TIMEOUT_MS);
    CHECK(g.cursor_version != version);
    CHECK(visible_cursors(&g, shown) == 1 && shown[0].client_id == second.client_id);

    version = g.cursor_version;
    game_on_disconnect(&g, 1);
    CHECK(g.cursor_version != version);
    CHECK(visible_cursors(&g, shown) == 0);

    version = g.cursor_version;
    game_on_disconnect(&g, 0);
    CHECK(g.cursor_version == version);
    game_free(&g);
}

static ProtoBudget last_budget(const Outbox *out)
{
    ProtoBudget budget = {0};
    for (int i = out->count - 1; i >= 0; i--)
    {
        if (out->msgs[i].type == MSG_BUDGET)
        {
            CHECK(proto_decode_budget(out->msgs[i].payload, out->msgs[i].payload_len, &budget));
            break;
        }
    }
    return budget;
}

static uint32_t last_ack_wait(const Outbox *out)
{
    ProtoPlaceAck ack = {0};
    for (int i = out->count - 1; i >= 0; i--)
    {
        if (out->msgs[i].type == MSG_PLACE_ACK)
        {
            CHECK(proto_decode_place_ack(out->msgs[i].payload, out->msgs[i].payload_len, &ack));
            break;
        }
    }
    return ack.cooldown_ms;
}

static void test_budget_message(void)
{
    uint8_t buf[32];
    ProtoBudget sent = {7, 10, 2500, 3000};
    ProtoBudget got;
    size_t len = proto_encode_budget(buf, sizeof(buf), &sent);
    CHECK(len == PROTO_HEADER_SIZE + PROTO_BUDGET_PAYLOAD_SIZE);
    CHECK(buf[0] == MSG_BUDGET);
    CHECK(proto_decode_budget(buf + PROTO_HEADER_SIZE, PROTO_BUDGET_PAYLOAD_SIZE, &got));
    CHECK(got.pixels_left == 7 && got.pixel_budget == 10);
    CHECK(got.next_pixel_ms == 2500 && got.refill_ms == 3000);
    CHECK(!proto_decode_budget(buf + PROTO_HEADER_SIZE, PROTO_BUDGET_PAYLOAD_SIZE - 1, &got));
}

static void test_budget_refills_one_pixel_at_a_time(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));
    game_set_pixel_budget(&g, 3);

    out.count = 0;
    join(&g, 0, TEST_IP);
    ProtoBudget budget = last_budget(&out);
    CHECK(budget.pixels_left == 3 && budget.pixel_budget == 3);
    CHECK(budget.next_pixel_ms == 0 && budget.refill_ms == 1000);

    out.count = 0;
    CHECK(send_place(&g, 0, 0, 0, 1, 0));
    CHECK(last_ack_wait(&out) == 0);
    budget = last_budget(&out);
    CHECK(budget.pixels_left == 2 && budget.next_pixel_ms == 1000);

    CHECK(send_place(&g, 0, 1, 0, 1, 0));
    out.count = 0;
    CHECK(send_place(&g, 0, 2, 0, 1, 0));
    CHECK(last_ack_wait(&out) == 1000);
    CHECK(last_budget(&out).pixels_left == 0);

    out.count = 0;
    CHECK(send_place(&g, 0, 3, 0, 1, 500));
    CHECK(last_reject_reason(&out) == REJECT_COOLDOWN);
    ProtoPlaceReject rej;
    CHECK(proto_decode_place_reject(out.msgs[0].payload, out.msgs[0].payload_len, &rej));
    CHECK(rej.remaining_ms == 500);
    budget = last_budget(&out);
    CHECK(budget.pixels_left == 0 && budget.next_pixel_ms == 500);
    CHECK(canvas_get(&g.canvas, 3, 0) == 0);

    CHECK(game_pixels_left(&g, 0, 1000) == 1);
    CHECK(game_pixels_left(&g, 0, 2000) == 2);
    CHECK(game_pixels_left(&g, 0, 3000) == 3);

    out.count = 0;
    CHECK(send_place(&g, 0, 3, 0, 1, 1000));
    CHECK(out.msgs[0].type == MSG_PLACE_ACK);
    CHECK(game_pixels_left(&g, 0, 2500) == 1);
    CHECK(game_next_pixel_ms(&g, 0, 2500) == 500);

    out.count = 0;
    CHECK(send_place(&g, 0, 4, 0, 1, 10000));
    CHECK(last_budget(&out).pixels_left == 2);
    game_free(&g);
}

static void test_reconnect_keeps_partial_budget(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));
    game_set_pixel_budget(&g, 3);

    join(&g, 0, TEST_IP);
    CHECK(send_place(&g, 0, 0, 0, 1, 0));
    CHECK(send_place(&g, 0, 1, 0, 1, 0));
    game_on_disconnect(&g, 0);

    join(&g, 0, TEST_IP);
    CHECK(game_pixels_left(&g, 0, 100) == 1);
    game_free(&g);
}

static void test_budget_edge_cases(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 0, capture_send, &out));
    game_set_pixel_budget(&g, 2);
    join(&g, 0, TEST_IP);
    for (int i = 0; i < 5; i++)
    {
        CHECK(send_place(&g, 0, (uint16_t)i, 0, 1, 0));
    }
    CHECK(game_pixels_left(&g, 0, 0) == 2);
    game_free(&g);

    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));
    game_set_pixel_budget(&g, 0);
    CHECK(g.pixel_budget == 1);
    game_set_pixel_budget(&g, 3);
    join(&g, 0, TEST_IP);
    CHECK(send_place(&g, 0, 0, 0, 1, 0));
    CHECK(send_place(&g, 0, 1, 0, 1, 0));
    CHECK(send_place(&g, 0, 2, 0, 1, 0));
    game_set_pixel_budget(&g, 1);
    CHECK(game_pixels_left(&g, 0, 0) == 0);
    CHECK(game_next_pixel_ms(&g, 0, 0) == 3000);
    CHECK(game_pixels_left(&g, 0, 3000) == 1);
    game_free(&g);
}

static void join_as(Game *g, int slot, uint32_t ip, const char *name)
{
    game_on_connect(g, slot, ip);
    CHECK(send_hello_as(g, slot, PROTO_VERSION, name));
}

static int count_sent(const Outbox *out, int slot, uint8_t type)
{
    int count = 0;
    for (int i = 0; i < out->count; i++)
    {
        if (out->msgs[i].slot == slot && out->msgs[i].type == type)
        {
            count++;
        }
    }
    return count;
}

static void test_name_messages(void)
{
    uint8_t buf[64];
    ProtoHello hello = {.proto_version = PROTO_VERSION};
    ProtoHello got_hello;

    size_t len = proto_encode_hello(buf, sizeof(buf), &hello);
    CHECK(len == PROTO_HEADER_SIZE + PROTO_HELLO_PAYLOAD_SIZE);
    CHECK(proto_decode_hello(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE, &got_hello));
    CHECK(got_hello.name[0] == '\0');

    snprintf(hello.name, sizeof(hello.name), "Ana Cruz");
    len = proto_encode_hello(buf, sizeof(buf), &hello);
    CHECK(len == PROTO_HEADER_SIZE + 2 + 8);
    CHECK(proto_decode_hello(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE, &got_hello));
    CHECK(strcmp(got_hello.name, "Ana Cruz") == 0);
    CHECK(!proto_decode_hello(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE - 1, &got_hello));

    CHECK(proto_name_is_valid("A"));
    CHECK(proto_name_is_valid("sixteen chars ok"));
    CHECK(!proto_name_is_valid(""));
    CHECK(!proto_name_is_valid(" Ana"));
    CHECK(!proto_name_is_valid("Ana "));
    CHECK(!proto_name_is_valid("seventeen chars!!"));
    CHECK(!proto_name_is_valid("tab\there"));

    snprintf(hello.name, sizeof(hello.name), " Ana");
    CHECK(proto_encode_hello(buf, sizeof(buf), &hello) == 0);

    ProtoPlayer player = {.client_id = 42};
    ProtoPlayer got_player;
    snprintf(player.name, sizeof(player.name), "Bo");
    len = proto_encode_player_joined(buf, sizeof(buf), &player);
    CHECK(len == PROTO_HEADER_SIZE + 5 + 2 && buf[0] == MSG_PLAYER_JOINED);
    CHECK(proto_decode_player_joined(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE,
                                     &got_player));
    CHECK(got_player.client_id == 42 && strcmp(got_player.name, "Bo") == 0);

    uint32_t left_id = 0;
    len = proto_encode_player_left(buf, sizeof(buf), 42);
    CHECK(buf[0] == MSG_PLAYER_LEFT);
    CHECK(proto_decode_player_left(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE, &left_id));
    CHECK(left_id == 42);

    CHECK(proto_encode_name_taken(buf, sizeof(buf)) == PROTO_HEADER_SIZE);
    CHECK(buf[0] == MSG_NAME_TAKEN);
}

static void test_players_get_names(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));

    join_as(&g, 0, TEST_IP, "Ana");
    CHECK(strcmp(g.clients[0].name, "Ana") == 0);

    join(&g, 1, OTHER_IP);
    CHECK(strcmp(g.clients[1].name, "Player 2") == 0);
    game_free(&g);
}

static void test_taken_name_can_retry(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));
    join_as(&g, 0, TEST_IP, "Ana");

    game_on_connect(&g, 1, OTHER_IP);
    out.count = 0;
    CHECK(send_hello_as(&g, 1, PROTO_VERSION, "aNA"));
    CHECK(out.count == 1 && out.msgs[0].type == MSG_NAME_TAKEN && out.msgs[0].slot == 1);
    CHECK(!g.clients[1].joined);

    out.count = 0;
    CHECK(send_hello_as(&g, 1, PROTO_VERSION, "Bea"));
    CHECK(g.clients[1].joined);
    CHECK(out.msgs[0].type == MSG_WELCOME);

    game_on_disconnect(&g, 0);
    join_as(&g, 2, TEST_IP, "ana");
    CHECK(g.clients[2].joined);
    game_free(&g);
}

static void test_everyone_learns_names(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));
    join_as(&g, 0, TEST_IP, "Ana");

    out.count = 0;
    join_as(&g, 1, OTHER_IP, "Bea");
    CHECK(count_sent(&out, 1, MSG_PLAYER_JOINED) == 2);
    CHECK(count_sent(&out, 0, MSG_PLAYER_JOINED) == 1);
    ProtoPlayer first;
    for (int i = 0; i < out.count; i++)
    {
        if (out.msgs[i].slot == 1 && out.msgs[i].type == MSG_PLAYER_JOINED)
        {
            CHECK(proto_decode_player_joined(out.msgs[i].payload, out.msgs[i].payload_len,
                                             &first));
            break;
        }
    }
    CHECK(first.client_id == g.clients[0].id && strcmp(first.name, "Ana") == 0);

    out.count = 0;
    uint32_t bea_id = g.clients[1].id;
    game_on_disconnect(&g, 1);
    CHECK(out.count == 1 && out.msgs[0].type == MSG_PLAYER_LEFT && out.msgs[0].slot == 0);
    uint32_t left_id = 0;
    CHECK(proto_decode_player_left(out.msgs[0].payload, out.msgs[0].payload_len, &left_id));
    CHECK(left_id == bea_id);

    out.count = 0;
    game_on_connect(&g, 1, OTHER_IP);
    game_on_disconnect(&g, 1);
    CHECK(out.count == 0);
    game_free(&g);
}

static void test_budget_follows_the_name(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));
    game_set_pixel_budget(&g, 3);

    join_as(&g, 0, TEST_IP, "Ana");
    CHECK(send_place(&g, 0, 0, 0, 1, 0));
    CHECK(send_place(&g, 0, 1, 0, 1, 0));
    game_on_disconnect(&g, 0);

    join_as(&g, 0, TEST_IP, "Bea");
    CHECK(game_pixels_left(&g, 0, 100) == 3);

    join_as(&g, 1, OTHER_IP, "ANA");
    CHECK(game_pixels_left(&g, 1, 100) == 1);

    join(&g, 2, TEST_IP);
    CHECK(game_pixels_left(&g, 2, 100) == 3);
    game_free(&g);
}

static bool send_admin(Game *g, int slot, const char *pin, uint8_t action, uint8_t pixel_budget,
                       uint32_t refill_ms)
{
    uint8_t buf[PROTO_HEADER_SIZE + PROTO_ADMIN_MAX_PAYLOAD_SIZE];
    ProtoAdmin req = {.action = action, .pixel_budget = pixel_budget, .refill_ms = refill_ms};
    snprintf(req.pin, sizeof(req.pin), "%s", pin);
    size_t n = proto_encode_admin(buf, sizeof(buf), &req);
    CHECK(n > 0);
    return game_on_message(g, slot, MSG_ADMIN, buf + PROTO_HEADER_SIZE, n - PROTO_HEADER_SIZE, 0);
}

static uint8_t last_admin_result(const Outbox *out)
{
    ProtoAdminReply reply = {0, 0xFF};
    for (int i = out->count - 1; i >= 0; i--)
    {
        if (out->msgs[i].type == MSG_ADMIN_RESULT)
        {
            CHECK(proto_decode_admin_result(out->msgs[i].payload, out->msgs[i].payload_len,
                                            &reply));
            break;
        }
    }
    return reply.result;
}

static void test_admin_messages(void)
{
    CHECK(proto_pin_is_valid("1234"));
    CHECK(proto_pin_is_valid("12345678"));
    CHECK(!proto_pin_is_valid("123"));
    CHECK(!proto_pin_is_valid("123456789"));
    CHECK(!proto_pin_is_valid("12a4"));
    CHECK(!proto_pin_is_valid(NULL));

    uint8_t buf[64];
    ProtoAdmin sent = {.pin = "2468", .action = ADMIN_SET_RULES, .pixel_budget = 9,
                       .refill_ms = 4500};
    ProtoAdmin got;
    size_t len = proto_encode_admin(buf, sizeof(buf), &sent);
    CHECK(len == PROTO_HEADER_SIZE + 7 + 4);
    CHECK(buf[0] == MSG_ADMIN);
    CHECK(proto_decode_admin(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE, &got));
    CHECK(strcmp(got.pin, "2468") == 0 && got.action == ADMIN_SET_RULES);
    CHECK(got.pixel_budget == 9 && got.refill_ms == 4500);
    CHECK(!proto_decode_admin(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE - 1, &got));
    buf[PROTO_HEADER_SIZE] = 3;
    CHECK(!proto_decode_admin(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE, &got));

    snprintf(sent.pin, sizeof(sent.pin), "12");
    CHECK(proto_encode_admin(buf, sizeof(buf), &sent) == 0);

    ProtoAdminReply reply = {ADMIN_CLEAR_CANVAS, ADMIN_WRONG_PIN};
    ProtoAdminReply got_reply;
    len = proto_encode_admin_result(buf, sizeof(buf), &reply);
    CHECK(len == PROTO_HEADER_SIZE + PROTO_ADMIN_RESULT_PAYLOAD_SIZE);
    CHECK(proto_decode_admin_result(buf + PROTO_HEADER_SIZE, len - PROTO_HEADER_SIZE, &got_reply));
    CHECK(got_reply.action == ADMIN_CLEAR_CANVAS && got_reply.result == ADMIN_WRONG_PIN);
}

static void test_admin_is_off_without_a_pin(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));
    CHECK(!game_set_admin_pin(&g, "12"));
    CHECK(g.admin_pin[0] == '\0');

    game_on_connect(&g, 0, TEST_IP);
    CHECK(!send_admin(&g, 0, "1234", ADMIN_CHECK_PIN, 0, 0));

    join(&g, 0, TEST_IP);
    out.count = 0;
    CHECK(send_admin(&g, 0, "1234", ADMIN_SET_RULES, 9, 100));
    CHECK(last_admin_result(&out) == ADMIN_DISABLED);
    CHECK(g.pixel_budget == 1 && g.cooldown_ms == 1000);
    game_free(&g);
}

static void test_admin_pin_tries_are_limited(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 1000, capture_send, &out));
    CHECK(game_set_admin_pin(&g, "1234"));
    join(&g, 0, TEST_IP);

    CHECK(send_admin(&g, 0, "0000", ADMIN_CHECK_PIN, 0, 0));
    CHECK(last_admin_result(&out) == ADMIN_WRONG_PIN);
    CHECK(send_admin(&g, 0, "1234", ADMIN_CHECK_PIN, 0, 0));
    CHECK(last_admin_result(&out) == ADMIN_OK);

    for (unsigned i = 1; i < GAME_MAX_WRONG_PINS; i++)
    {
        CHECK(send_admin(&g, 0, "9999", ADMIN_CHECK_PIN, 0, 0));
    }
    out.count = 0;
    CHECK(!send_admin(&g, 0, "9999", ADMIN_CHECK_PIN, 0, 0));
    CHECK(last_admin_result(&out) == ADMIN_WRONG_PIN);
    game_free(&g);
}

static void test_admin_changes_the_rules_for_everyone(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 5000, capture_send, &out));
    CHECK(game_set_admin_pin(&g, "1234"));
    join_as(&g, 0, TEST_IP, "Ana");
    join_as(&g, 1, OTHER_IP, "Bea");
    join_as(&g, 2, OTHER_IP, "Cy");
    CHECK(send_place(&g, 1, 0, 0, 1, 0));
    CHECK(send_place(&g, 2, 1, 0, 1, 0));
    game_on_disconnect(&g, 2);
    CHECK(game_pixels_left(&g, 1, 0) == 0);

    out.count = 0;
    CHECK(send_admin(&g, 0, "1234", ADMIN_SET_RULES, 3, 2000));
    CHECK(last_admin_result(&out) == ADMIN_OK);
    CHECK(g.pixel_budget == 3 && g.cooldown_ms == 2000);
    CHECK(count_sent(&out, 0, MSG_BUDGET) == 1);
    CHECK(count_sent(&out, 1, MSG_BUDGET) == 1);
    ProtoBudget budget = last_budget(&out);
    CHECK(budget.pixels_left == 3 && budget.pixel_budget == 3 && budget.refill_ms == 2000);

    CHECK(send_place(&g, 1, 0, 1, 1, 0));
    CHECK(send_place(&g, 1, 1, 1, 1, 0));
    CHECK(send_place(&g, 1, 2, 1, 1, 0));
    out.count = 0;
    CHECK(send_place(&g, 1, 3, 1, 1, 0));
    CHECK(last_reject_reason(&out) == REJECT_COOLDOWN);

    join_as(&g, 2, OTHER_IP, "Cy");
    CHECK(game_pixels_left(&g, 2, 0) == 3);

    out.count = 0;
    CHECK(send_admin(&g, 0, "1234", ADMIN_SET_RULES, 0, 2000));
    CHECK(last_admin_result(&out) == ADMIN_BAD_RULES);
    CHECK(send_admin(&g, 0, "1234", ADMIN_SET_RULES, 4, PROTO_MAX_REFILL_MS + 1));
    CHECK(last_admin_result(&out) == ADMIN_BAD_RULES);
    CHECK(g.pixel_budget == 3 && g.cooldown_ms == 2000);
    CHECK(count_sent(&out, 1, MSG_BUDGET) == 0);
    game_free(&g);
}

static void test_admin_clears_the_canvas(void)
{
    Game g;
    Outbox out = {0};
    CHECK(game_init(&g, 16, 8, 0, capture_send, &out));
    CHECK(game_set_admin_pin(&g, "1234"));
    join_as(&g, 0, TEST_IP, "Ana");
    join_as(&g, 1, OTHER_IP, "Bea");
    CHECK(send_place(&g, 1, 3, 3, 7, 0));
    g.unsaved_changes = false;

    out.count = 0;
    CHECK(send_admin(&g, 0, "1234", ADMIN_CLEAR_CANVAS, 0, 0));
    CHECK(last_admin_result(&out) == ADMIN_OK);
    CHECK(canvas_get(&g.canvas, 3, 3) == 0);
    CHECK(g.unsaved_changes);
    CHECK(count_sent(&out, 0, MSG_CANVAS_SNAPSHOT) == 1);
    CHECK(count_sent(&out, 1, MSG_CANVAS_SNAPSHOT) == 1);

    canvas_set(&g.canvas, 5, 5, 2);
    out.count = 0;
    CHECK(send_admin(&g, 1, "4321", ADMIN_CLEAR_CANVAS, 0, 0));
    CHECK(last_admin_result(&out) == ADMIN_WRONG_PIN);
    CHECK(canvas_get(&g.canvas, 5, 5) == 2);
    CHECK(count_sent(&out, 0, MSG_CANVAS_SNAPSHOT) == 0);
    game_free(&g);
}

int main(void)
{
    test_canvas();
    test_init_limits();
    test_handshake();
    test_placement();
    test_reconnect_keeps_cooldown();
    test_reconnect_after_cooldown_ends();
    test_cooldown_is_per_ip();
    test_clients_on_one_ip_have_separate_cooldowns();
    test_leaving_without_placing_sets_no_cooldown();
    test_full_cooldown_memory_forgets_soonest();
    test_canvas_save_and_load();
    test_canvas_load_rejects_bad_files();
    test_game_saves_only_after_changes();
    test_game_restores_saved_canvas();
    test_cursor_packets();
    test_cursor_moves();
    test_cursor_rejects_bad_updates();
    test_cursor_disappears();
    test_budget_message();
    test_budget_refills_one_pixel_at_a_time();
    test_reconnect_keeps_partial_budget();
    test_budget_edge_cases();
    test_name_messages();
    test_players_get_names();
    test_taken_name_can_retry();
    test_everyone_learns_names();
    test_budget_follows_the_name();
    test_admin_messages();
    test_admin_is_off_without_a_pin();
    test_admin_pin_tries_are_limited();
    test_admin_changes_the_rules_for_everyone();
    test_admin_clears_the_canvas();

    if (failures == 0)
    {
        printf("all server logic tests passed\n");
        return 0;
    }
    printf("%d check(s) failed\n", failures);
    return 1;
}
