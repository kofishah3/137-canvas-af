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
    uint8_t payload[16];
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

static bool send_hello(Game *g, int slot, uint8_t version)
{
    uint8_t buf[16];
    ProtoHello h = {version};
    size_t n = proto_encode_hello(buf, sizeof(buf), &h);
    return game_on_message(g, slot, MSG_HELLO, buf + PROTO_HEADER_SIZE, n - PROTO_HEADER_SIZE, 0);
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
    const Sent *s = &out->msgs[out->count - 1];
    return s->type == MSG_PLACE_REJECT ? s->payload[0] : 0;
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
    CHECK(out.count == 2);
    CHECK(out.msgs[0].type == MSG_WELCOME && out.msgs[0].slot == 0);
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
    CHECK(out.count == 3);
    CHECK(out.msgs[0].type == MSG_PLACE_ACK && out.msgs[0].slot == 0);
    CHECK(out.msgs[1].type == MSG_PIXEL_UPDATE && out.msgs[1].slot == 0);
    CHECK(out.msgs[2].type == MSG_PIXEL_UPDATE && out.msgs[2].slot == 1);
    ProtoPixelUpdate upd;
    CHECK(proto_decode_pixel_update(out.msgs[1].payload, out.msgs[1].payload_len, &upd));
    CHECK(upd.x == 15 && upd.y == 7 && upd.color == 5 && upd.placed_by_client_id == 1);

    out.count = 0;
    CHECK(send_place(&g, 0, 0, 0, 1, 3000));
    CHECK(out.count == 1 && last_reject_reason(&out) == REJECT_COOLDOWN);
    ProtoPlaceReject rej;
    CHECK(proto_decode_place_reject(out.msgs[0].payload, out.msgs[0].payload_len, &rej));
    CHECK(rej.remaining_ms == 3000);
    CHECK(canvas_get(&g.canvas, 0, 0) == 0);

    out.count = 0;
    CHECK(send_place(&g, 1, 0, 0, 2, 3000));
    CHECK(out.count == 3 && out.msgs[0].type == MSG_PLACE_ACK);

    out.count = 0;
    CHECK(send_place(&g, 0, 0, 0, 1, 6000));
    CHECK(out.count == 3 && out.msgs[0].type == MSG_PLACE_ACK);
    CHECK(canvas_get(&g.canvas, 0, 0) == 1);

    game_on_disconnect(&g, 1);
    out.count = 0;
    CHECK(send_place(&g, 0, 2, 2, 4, 20000));
    CHECK(out.count == 2);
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
    CHECK(out.count == 1 && last_reject_reason(&out) == REJECT_COOLDOWN);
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

    if (failures == 0)
    {
        printf("all server logic tests passed\n");
        return 0;
    }
    printf("%d check(s) failed\n", failures);
    return 1;
}
