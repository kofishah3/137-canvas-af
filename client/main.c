#include "raylib.h"
#include "admin_panel.h"
#include "net_client.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SIDEBAR_WIDTH 200
#define PALETTE_COLUMNS 4
#define PALETTE_BUTTON_SIZE 32
#define PALETTE_SPACING 8
#define CURSOR_MARKER_RADIUS 4.0f
#define CURSOR_LABEL_FONT_SIZE 12
#define NOTICE_SECONDS 2.5f
#define IDLE_LOGOUT_SECONDS 60.0
#define FEED_LINES 5
#define FEED_LINE_SIZE 64
#define NAME_BOX_WIDTH 360
#define NAME_BOX_HEIGHT 48
#define SERVER_IP_SIZE 16
#define GRID_MIN_CELL_SIZE 6.0f
#define GRID_COLOR ((Color){128, 128, 128, 110})

typedef enum
{
    SCREEN_NAME,
    SCREEN_CANVAS
} Screen;

typedef struct
{
    char lines[FEED_LINES][FEED_LINE_SIZE];
    uint32_t last_placer_id;
    int last_placer_count;
} ActivityFeed;

typedef struct
{
    char text[PROTO_NAME_MAX + 1];
    char error[128];
} NameEntry;

typedef struct
{
    Image image;
    Texture2D texture;
    uint8_t selected_color;
    float zoom;
    Vector2 pan;
    char notice[128];
    float notice_remaining;
    ActivityFeed feed;
    bool player_list_loaded;
    char server_ip[SERVER_IP_SIZE];
    bool server_ip_focused;
    bool show_grid;
    AdminPanel admin;
    uint8_t known_pixel_budget;
    uint32_t known_refill_ms;
} CanvasScreen;

static void update_canvas_texture(NetClient *client, const NetClientView *view,
                                  Image *image, Texture2D *texture)
{
    if (view == NULL || !view->canvas_dirty || view->canvas_pixels == NULL ||
        view->canvas_width == 0 || view->canvas_height == 0)
    {
        return;
    }

    if (image->data == NULL || image->width != view->canvas_width ||
        image->height != view->canvas_height || texture->id == 0)
    {
        if (texture->id != 0)
        {
            UnloadTexture(*texture);
            *texture = (Texture2D){0};
        }
        if (image->data != NULL)
        {
            UnloadImage(*image);
            *image = (Image){0};
        }

        *image = GenImageColor(view->canvas_width, view->canvas_height, WHITE);
        if (image->data == NULL)
        {
            return;
        }

        *texture = LoadTextureFromImage(*image);
        if (texture->id == 0)
        {
            return;
        }
        SetTextureFilter(*texture, TEXTURE_FILTER_POINT);
    }

    Color *pixels = (Color *)image->data;
    size_t pixel_count = (size_t)view->canvas_width * (size_t)view->canvas_height;
    uint8_t palette_size = view->palette_size;
    if (palette_size == 0 || palette_size > PROTO_PALETTE_MAX)
    {
        palette_size = PROTO_PALETTE_MAX;
    }

    for (size_t i = 0; i < pixel_count; i++)
    {
        uint8_t color_index = view->canvas_pixels[i];
        if (color_index >= palette_size)
        {
            color_index = 0;
        }
        ProtoColor color = PROTO_DEFAULT_PALETTE[color_index];
        pixels[i] = (Color){color.r, color.g, color.b, 255};
    }

    UpdateTexture(*texture, pixels);
    net_client_clear_dirty(client);
}

static Rectangle canvas_area(void)
{
    return (Rectangle){
        (float)SIDEBAR_WIDTH + 16.0f,
        16.0f,
        (float)GetScreenWidth() - (float)SIDEBAR_WIDTH - 32.0f,
        (float)GetScreenHeight() - 32.0f
    };
}

static Rectangle canvas_destination(const NetClientView *view, float zoom, Vector2 pan)
{
    Rectangle destination = {0};
    Rectangle area = canvas_area();
    if (view == NULL || view->canvas_width == 0 || view->canvas_height == 0 ||
        area.width <= 0.0f || area.height <= 0.0f)
    {
        return destination;
    }

    float scale_x = area.width / (float)view->canvas_width;
    float scale_y = area.height / (float)view->canvas_height;
    float scale = (scale_x < scale_y ? scale_x : scale_y) * zoom;
    destination.width = (float)view->canvas_width * scale;
    destination.height = (float)view->canvas_height * scale;
    destination.x = area.x + (area.width - destination.width) * 0.5f + pan.x;
    destination.y = area.y + (area.height - destination.height) * 0.5f + pan.y;
    return destination;
}

static float clamp_float(float value, float low, float high)
{
    return value < low ? low : (value > high ? high : value);
}

static Vector2 clamp_canvas_pan(const NetClientView *view, float zoom, Vector2 pan)
{
    Rectangle centered = canvas_destination(view, zoom, (Vector2){0});
    if (centered.width <= 0.0f || centered.height <= 0.0f)
    {
        return pan;
    }
    Rectangle area = canvas_area();
    float slack_x = fabsf(area.width - centered.width) * 0.5f;
    float slack_y = fabsf(area.height - centered.height) * 0.5f;
    return (Vector2){clamp_float(pan.x, -slack_x, slack_x), clamp_float(pan.y, -slack_y, slack_y)};
}

static bool mouse_to_pixel(const NetClientView *view, Rectangle destination, Vector2 mouse,
                           uint16_t *out_x, uint16_t *out_y)
{
    if (view == NULL || view->state != NET_STATE_CONNECTED || !IsCursorOnScreen() ||
        mouse.x < (float)SIDEBAR_WIDTH ||
        destination.width <= 0.0f || destination.height <= 0.0f ||
        !CheckCollisionPointRec(mouse, destination))
    {
        return false;
    }
    uint32_t x = (uint32_t)(((mouse.x - destination.x) / destination.width) * view->canvas_width);
    uint32_t y = (uint32_t)(((mouse.y - destination.y) / destination.height) * view->canvas_height);
    *out_x = (uint16_t)(x < view->canvas_width ? x : view->canvas_width - 1u);
    *out_y = (uint16_t)(y < view->canvas_height ? y : view->canvas_height - 1u);
    return true;
}

static Color cursor_color(uint32_t client_id)
{
    float hue = (float)((client_id * 137u) % 360u);
    return ColorFromHSV(hue, 0.8f, 0.95f);
}

static const char *player_label(const NetClient *client, uint32_t client_id)
{
    const char *name = net_client_player_name(client, client_id);
    return name != NULL ? name : TextFormat("#%u", (unsigned)client_id);
}

static void draw_other_cursors(const NetClient *client, const NetClientView *view,
                               Rectangle destination)
{
    ProtoCursor cursors[PROTO_CURSOR_BATCH_MAX];
    size_t count = net_client_get_cursors(client, cursors, PROTO_CURSOR_BATCH_MAX);
    float pixel_width = destination.width / (float)view->canvas_width;
    float pixel_height = destination.height / (float)view->canvas_height;

    for (size_t i = 0; i < count; i++)
    {
        if (cursors[i].x >= view->canvas_width || cursors[i].y >= view->canvas_height)
        {
            continue;
        }
        Vector2 center = {
            destination.x + ((float)cursors[i].x + 0.5f) * pixel_width,
            destination.y + ((float)cursors[i].y + 0.5f) * pixel_height
        };
        Color color = cursor_color(cursors[i].client_id);
        DrawCircleV(center, CURSOR_MARKER_RADIUS + 1.5f, BLACK);
        DrawCircleV(center, CURSOR_MARKER_RADIUS, color);

        const char *label = player_label(client, cursors[i].client_id);
        int label_x = (int)center.x + 8;
        int label_y = (int)center.y - CURSOR_LABEL_FONT_SIZE - 2;
        int label_width = MeasureText(label, CURSOR_LABEL_FONT_SIZE);
        DrawRectangle(label_x - 3, label_y - 2, label_width + 6, CURSOR_LABEL_FONT_SIZE + 4,
                      (Color){0, 0, 0, 170});
        DrawText(label, label_x, label_y, CURSOR_LABEL_FONT_SIZE, color);
    }
}

static void draw_grid(const NetClientView *view, Rectangle destination)
{
    float cell_width = destination.width / (float)view->canvas_width;
    float cell_height = destination.height / (float)view->canvas_height;
    if (cell_width < GRID_MIN_CELL_SIZE || cell_height < GRID_MIN_CELL_SIZE)
    {
        return;
    }

    float screen_width = (float)GetScreenWidth();
    float screen_height = (float)GetScreenHeight();
    for (uint16_t x = 0; x <= view->canvas_width; x++)
    {
        float line_x = destination.x + (float)x * cell_width;
        if (line_x >= 0.0f && line_x <= screen_width)
        {
            DrawRectangleRec((Rectangle){line_x, destination.y, 1.0f, destination.height},
                             GRID_COLOR);
        }
    }
    for (uint16_t y = 0; y <= view->canvas_height; y++)
    {
        float line_y = destination.y + (float)y * cell_height;
        if (line_y >= 0.0f && line_y <= screen_height)
        {
            DrawRectangleRec((Rectangle){destination.x, line_y, destination.width, 1.0f},
                             GRID_COLOR);
        }
    }
}

static void draw_hover_preview(const NetClient *client, const NetClientView *view,
                               Rectangle destination, uint16_t x, uint16_t y,
                               uint8_t selected_color, Color color)
{
    float cell_width = destination.width / (float)view->canvas_width;
    float cell_height = destination.height / (float)view->canvas_height;
    Rectangle cell = {destination.x + (float)x * cell_width,
                      destination.y + (float)y * cell_height,
                      cell_width, cell_height};
    DrawRectangleRec(cell, color);

    uint8_t current_color = 0;
    if (net_client_get_pixel(client, x, y, &current_color) && current_color == selected_color)
    {
        int brightness = (color.r * 299 + color.g * 587 + color.b * 114) / 1000;
        DrawRectangleLinesEx(cell, 1.0f, brightness > 128 ? DARKGRAY : RAYWHITE);
    }
}

static void draw_pixel_position(uint16_t x, uint16_t y)
{
    const char *label = TextFormat("Pixel: %u, %u", (unsigned)x, (unsigned)y);
    int label_x = SIDEBAR_WIDTH + 16;
    int label_y = GetScreenHeight() - 28;
    DrawRectangle(label_x - 6, label_y - 4, MeasureText(label, 14) + 12, 22,
                  (Color){0, 0, 0, 180});
    DrawText(label, label_x, label_y, 14, RAYWHITE);
}

static Rectangle palette_button(int index)
{
    int column = index % PALETTE_COLUMNS;
    int row = index / PALETTE_COLUMNS;
    return (Rectangle){
        18.0f + (float)(column * (PALETTE_BUTTON_SIZE + PALETTE_SPACING)),
        178.0f + (float)(row * (PALETTE_BUTTON_SIZE + PALETTE_SPACING)),
        PALETTE_BUTTON_SIZE,
        PALETTE_BUTTON_SIZE
    };
}

static Color palette_color(uint8_t index)
{
    ProtoColor color = PROTO_DEFAULT_PALETTE[index];
    return (Color){color.r, color.g, color.b, 255};
}

static Rectangle done_button(void)
{
    return (Rectangle){16.0f, (float)GetScreenHeight() - 48.0f, SIDEBAR_WIDTH - 32.0f, 32.0f};
}

static Rectangle server_ip_field(void)
{
    return (Rectangle){(float)SIDEBAR_WIDTH + 24.0f, 104.0f, 200.0f, 32.0f};
}

static Rectangle connect_button(void)
{
    return (Rectangle){(float)SIDEBAR_WIDTH + 232.0f, 104.0f, 110.0f, 32.0f};
}

static bool manual_connect_visible(const NetClientView *view)
{
    return view->state == NET_STATE_ERROR || view->state == NET_STATE_DISCONNECTED;
}

static bool ip_is_valid(const char *text)
{
    for (int part = 0; part < 4; part++)
    {
        int value = 0;
        int digits = 0;
        while (*text >= '0' && *text <= '9')
        {
            value = value * 10 + (*text - '0');
            digits++;
            text++;
        }
        if (digits == 0 || digits > 3 || value > 255)
        {
            return false;
        }
        if (part < 3 && *text++ != '.')
        {
            return false;
        }
    }
    return *text == '\0';
}

static void feed_add(ActivityFeed *feed, const char *line)
{
    memmove(feed->lines[1], feed->lines[0], (FEED_LINES - 1) * FEED_LINE_SIZE);
    snprintf(feed->lines[0], FEED_LINE_SIZE, "%s", line);
    feed->last_placer_id = 0;
    feed->last_placer_count = 0;
}

static void feed_add_placement(ActivityFeed *feed, uint32_t client_id, const char *name)
{
    if (feed->last_placer_id == client_id && feed->last_placer_count > 0)
    {
        feed->last_placer_count++;
        snprintf(feed->lines[0], FEED_LINE_SIZE, "%s placed %d pixels", name,
                 feed->last_placer_count);
        return;
    }
    feed_add(feed, TextFormat("%s placed a pixel", name));
    feed->last_placer_id = client_id;
    feed->last_placer_count = 1;
}

static void show_notice(CanvasScreen *screen, const char *text)
{
    snprintf(screen->notice, sizeof(screen->notice), "%s", text);
    screen->notice_remaining = NOTICE_SECONDS;
}

static void reset_canvas_screen(CanvasScreen *screen)
{
    screen->zoom = 1.0f;
    screen->pan = (Vector2){0};
    screen->notice[0] = '\0';
    screen->notice_remaining = 0.0f;
    memset(&screen->feed, 0, sizeof(screen->feed));
    screen->player_list_loaded = false;
    screen->server_ip_focused = false;
    screen->known_pixel_budget = 0;
    screen->known_refill_ms = 0;
    admin_panel_forget(&screen->admin);
}

static Rectangle admin_area(void)
{
    return (Rectangle){(float)SIDEBAR_WIDTH, 0.0f, (float)(GetScreenWidth() - SIDEBAR_WIDTH),
                       (float)GetScreenHeight()};
}

static void note_rule_changes(CanvasScreen *screen, const NetClientView *view)
{
    if (view->state != NET_STATE_CONNECTED || view->pixel_budget == 0)
    {
        return;
    }
    bool changed = view->pixel_budget != screen->known_pixel_budget ||
                   view->refill_ms != screen->known_refill_ms;
    if (changed && screen->known_pixel_budget != 0)
    {
        feed_add(&screen->feed, TextFormat("New rules: %u px, +1 every %s",
                                           (unsigned)view->pixel_budget,
                                           refill_text(view->refill_ms)));
    }
    screen->known_pixel_budget = view->pixel_budget;
    screen->known_refill_ms = view->refill_ms;
}

static void trim_trailing_spaces(char *text)
{
    size_t len = strlen(text);
    while (len > 0 && text[len - 1] == ' ')
    {
        text[--len] = '\0';
    }
}

static void type_name(NameEntry *entry)
{
    size_t len = strlen(entry->text);
    int key = GetCharPressed();
    while (key > 0)
    {
        bool printable = key >= ' ' && key <= '~';
        bool leading_space = key == ' ' && len == 0;
        if (printable && !leading_space && len < PROTO_NAME_MAX)
        {
            entry->text[len++] = (char)key;
            entry->text[len] = '\0';
            entry->error[0] = '\0';
        }
        key = GetCharPressed();
    }
    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && len > 0)
    {
        entry->text[len - 1] = '\0';
    }
}

static bool submit_name(NetClient *client, NameEntry *entry)
{
    trim_trailing_spaces(entry->text);
    if (!net_client_set_name(client, entry->text))
    {
        snprintf(entry->error, sizeof(entry->error), "Type a name (up to %u characters)",
                 (unsigned)PROTO_NAME_MAX);
        return false;
    }
    entry->error[0] = '\0';
    if (!net_client_discover(client, 0))
    {
        snprintf(entry->error, sizeof(entry->error), "%s",
                 net_client_get_view(client)->last_error);
        return false;
    }
    return true;
}

static void type_server_ip(char *server_ip)
{
    size_t len = strlen(server_ip);
    int key = GetCharPressed();
    while (key > 0)
    {
        bool allowed = (key >= '0' && key <= '9') || key == '.';
        if (allowed && len + 1 < SERVER_IP_SIZE)
        {
            server_ip[len++] = (char)key;
            server_ip[len] = '\0';
        }
        key = GetCharPressed();
    }
    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && len > 0)
    {
        server_ip[len - 1] = '\0';
    }
}

static void connect_manually(NetClient *client, CanvasScreen *screen)
{
    screen->server_ip_focused = false;
    if (!ip_is_valid(screen->server_ip))
    {
        show_notice(screen, "Type an IP like 192.168.1.10");
        return;
    }
    if (!net_client_connect(client, screen->server_ip, (uint16_t)PROTO_DEFAULT_TCP_PORT))
    {
        show_notice(screen, net_client_get_view(client)->last_error);
    }
}

static void log_out(NetClient *client, Screen *current, NameEntry *entry, const char *reason)
{
    net_client_disconnect(client);
    *current = SCREEN_NAME;
    entry->text[0] = '\0';
    snprintf(entry->error, sizeof(entry->error), "%s", reason);
}

static bool user_is_active(void)
{
    Vector2 mouse_delta = GetMouseDelta();
    return mouse_delta.x != 0.0f || mouse_delta.y != 0.0f || GetMouseWheelMove() != 0.0f ||
           IsMouseButtonDown(MOUSE_BUTTON_LEFT) || IsMouseButtonDown(MOUSE_BUTTON_RIGHT) ||
           GetKeyPressed() != 0;
}

static void handle_events(NetClient *client, CanvasScreen *screen, Screen *current,
                          NameEntry *entry)
{
    const NetClientView *view = net_client_get_view(client);
    NetEvent event;
    while (net_client_pop_event(client, &event))
    {
        if (*current != SCREEN_CANVAS)
        {
            continue;
        }
        switch (event.type)
        {
        case NET_EVENT_PLACE_REJECT:
            show_notice(screen, proto_reject_reason_str(event.data.reject.reason));
            break;
        case NET_EVENT_NAME_TAKEN:
            net_client_disconnect(client);
            *current = SCREEN_NAME;
            snprintf(entry->error, sizeof(entry->error),
                     "\"%s\" is already playing, pick another name", entry->text);
            break;
        case NET_EVENT_PLAYER_JOINED:
            if (event.data.player.client_id == view->client_id)
            {
                screen->player_list_loaded = true;
                feed_add(&screen->feed, TextFormat("You joined as %s", event.data.player.name));
            }
            else if (screen->player_list_loaded)
            {
                feed_add(&screen->feed, TextFormat("%s joined", event.data.player.name));
            }
            break;
        case NET_EVENT_PLAYER_LEFT:
            feed_add(&screen->feed, TextFormat("%s left", event.data.player.name[0] != '\0'
                                                              ? event.data.player.name
                                                              : "Someone"));
            break;
        case NET_EVENT_SNAPSHOT_RECEIVED:
            if (screen->player_list_loaded)
            {
                feed_add(&screen->feed, "The canvas was cleared");
            }
            break;
        case NET_EVENT_ADMIN_RESULT:
            admin_panel_on_result(&screen->admin, &event.data.admin, view);
            break;
        case NET_EVENT_PIXEL_UPDATE:
        {
            uint32_t placer = event.data.pixel.placed_by_client_id;
            const char *name = placer == view->client_id ? "You" : player_label(client, placer);
            feed_add_placement(&screen->feed, placer, name);
            break;
        }
        default:
            break;
        }
    }
}

static void update_canvas_screen(NetClient *client, CanvasScreen *screen, Screen *current,
                                 NameEntry *entry)
{
    const NetClientView *view = net_client_get_view(client);
    update_canvas_texture(client, view, &screen->image, &screen->texture);
    note_rule_changes(screen, view);
    if (view->state != NET_STATE_CONNECTED)
    {
        screen->player_list_loaded = false;
        admin_panel_close(&screen->admin);
    }

    if (screen->notice_remaining > 0.0f)
    {
        screen->notice_remaining -= GetFrameTime();
    }
    if (view->state == NET_STATE_CONNECTED && admin_panel_shortcut_pressed())
    {
        admin_panel_open(&screen->admin, view);
    }
    if (admin_panel_is_open(&screen->admin))
    {
        net_client_set_cursor(client, false, 0, 0);
        admin_panel_update(&screen->admin, client, admin_area());
        return;
    }

    uint8_t palette_size = view->palette_size;
    if (palette_size == 0 || palette_size > PROTO_PALETTE_MAX)
    {
        palette_size = PROTO_PALETTE_MAX;
    }
    if (screen->selected_color >= palette_size)
    {
        screen->selected_color = 0;
    }

    Vector2 mouse = GetMousePosition();
    Rectangle destination = canvas_destination(view, screen->zoom, screen->pan);
    uint16_t hovered_x = 0;
    uint16_t hovered_y = 0;
    bool mouse_on_canvas = mouse_to_pixel(view, destination, mouse, &hovered_x, &hovered_y);
    net_client_set_cursor(client, mouse_on_canvas, hovered_x, hovered_y);

    bool manual_connect = manual_connect_visible(view);
    if (!manual_connect)
    {
        screen->server_ip_focused = false;
    }

    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
    {
        if (CheckCollisionPointRec(mouse, done_button()))
        {
            log_out(client, current, entry, "Thanks for playing!");
            return;
        }

        screen->server_ip_focused = manual_connect &&
                                    CheckCollisionPointRec(mouse, server_ip_field());
        if (manual_connect && CheckCollisionPointRec(mouse, connect_button()))
        {
            connect_manually(client, screen);
        }

        bool picked_color = false;
        for (int i = 0; i < palette_size; i++)
        {
            if (CheckCollisionPointRec(mouse, palette_button(i)))
            {
                screen->selected_color = (uint8_t)i;
                picked_color = true;
                break;
            }
        }
        if (!picked_color && mouse_on_canvas &&
            !net_client_send_pixel(client, hovered_x, hovered_y, screen->selected_color))
        {
            show_notice(screen, view->status_message);
        }
    }

    if (screen->server_ip_focused)
    {
        type_server_ip(screen->server_ip);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER))
        {
            connect_manually(client, screen);
        }
    }

    if (mouse_on_canvas)
    {
        float wheel = GetMouseWheelMove();
        if (wheel > 0.0f)
        {
            screen->zoom *= 1.2f;
        }
        else if (wheel < 0.0f)
        {
            screen->zoom /= 1.2f;
        }
        if (screen->zoom < 1.0f)
        {
            screen->zoom = 1.0f;
            screen->pan = (Vector2){0};
        }
        if (screen->zoom > 12.0f)
        {
            screen->zoom = 12.0f;
        }
    }
    if (IsKeyPressed(KEY_G))
    {
        screen->show_grid = !screen->show_grid;
    }
    if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT))
    {
        Vector2 delta = GetMouseDelta();
        screen->pan.x += delta.x;
        screen->pan.y += delta.y;
    }
    screen->pan = clamp_canvas_pan(view, screen->zoom, screen->pan);

    if (IsKeyPressed(KEY_R) && !screen->server_ip_focused &&
        view->state != NET_STATE_CONNECTED && !net_client_discover(client, 0))
    {
        show_notice(screen, view->last_error);
    }
}

static void draw_progress_bar(int y, float fraction, Color color)
{
    DrawRectangle(16, y, 164, 10, DARKGRAY);
    if (fraction > 1.0f)
    {
        fraction = 1.0f;
    }
    if (fraction > 0.0f)
    {
        DrawRectangle(16, y, (int)(164.0f * fraction), 10, color);
    }
}

static void draw_pixel_budget(const NetClientView *view, int y)
{
    DrawText("Pixels", 16, y, 16, LIGHTGRAY);
    if (view->state != NET_STATE_CONNECTED)
    {
        DrawText("--", 16, y + 22, 20, RAYWHITE);
        return;
    }

    if (view->pixel_budget == 0)
    {
        uint32_t cooldown = view->cooldown_remaining_ms;
        DrawText(cooldown > 0 ? TextFormat("next in %.1f s", (double)cooldown / 1000.0) : "ready",
                 16, y + 22, 16, RAYWHITE);
        float fraction = view->cooldown_duration_ms > 0
                             ? (float)cooldown / (float)view->cooldown_duration_ms
                             : 0.0f;
        draw_progress_bar(y + 46, fraction, ORANGE);
        return;
    }

    Color count_color = view->pixels_left > 0 ? RAYWHITE : ORANGE;
    DrawText(TextFormat("%u / %u", (unsigned)view->pixels_left, (unsigned)view->pixel_budget),
             16, y + 22, 20, count_color);
    const char *next = view->next_pixel_ms > 0
                           ? TextFormat("next in %.1f s", (double)view->next_pixel_ms / 1000.0)
                           : "full";
    DrawText(next, 100, y + 26, 12, LIGHTGRAY);
    float fraction = view->refill_ms > 0 && view->next_pixel_ms > 0
                         ? 1.0f - (float)view->next_pixel_ms / (float)view->refill_ms
                         : 1.0f;
    draw_progress_bar(y + 46, fraction, view->pixels_left > 0 ? SKYBLUE : ORANGE);
}

static void draw_feed(const ActivityFeed *feed, int y)
{
    DrawText("Activity", 16, y, 16, LIGHTGRAY);
    for (int i = 0; i < FEED_LINES; i++)
    {
        unsigned char alpha = (unsigned char)(255 - i * 40);
        DrawText(feed->lines[i], 16, y + 22 + i * 16, 11, (Color){245, 245, 245, alpha});
    }
}

static void draw_sidebar(const NetClientView *view, const CanvasScreen *screen,
                         uint8_t palette_size)
{
    DrawRectangle(0, 0, SIDEBAR_WIDTH, GetScreenHeight(), (Color){45, 48, 54, 255});
    DrawText("Shared Canvas", 16, 16, 20, RAYWHITE);
    DrawText("Playing as", 16, 50, 12, LIGHTGRAY);
    DrawText(view->player_name, 16, 66, 18, RAYWHITE);
    bool connected = view->state == NET_STATE_CONNECTED;
    DrawText(net_state_str(view->state), 16, 92, 12, connected ? GREEN : YELLOW);
    DrawText(TextFormat("Server: %s", view->server_ip[0] != '\0' ? view->server_ip : "-"),
             16, 108, 12, RAYWHITE);
    DrawText(TextFormat("Canvas: %u x %u", (unsigned)view->canvas_width,
                        (unsigned)view->canvas_height),
             16, 124, 12, RAYWHITE);

    DrawText("Palette", 16, 154, 16, LIGHTGRAY);
    for (int i = 0; i < palette_size; i++)
    {
        Rectangle button = palette_button(i);
        DrawRectangleRec(button, palette_color((uint8_t)i));
        if (screen->selected_color == i)
        {
            DrawRectangleLines((int)button.x - 2, (int)button.y - 2,
                               (int)button.width + 4, (int)button.height + 4, GOLD);
        }
        DrawText(TextFormat("%d", i), (int)button.x + 11, (int)button.y + 9,
                 14, i < 2 ? BLACK : WHITE);
    }

    draw_pixel_budget(view, 350);
    DrawText("Left-click: place pixel", 16, 416, 11, LIGHTGRAY);
    DrawText("Wheel: zoom  Right-drag: pan", 16, 432, 11, LIGHTGRAY);
    DrawText(screen->show_grid ? "G: hide grid (zoom in to see it)" : "G: show grid",
             16, 448, 11, LIGHTGRAY);
    draw_feed(&screen->feed, 470);

    Rectangle done = done_button();
    bool hovered = CheckCollisionPointRec(GetMousePosition(), done);
    DrawRectangleRec(done, hovered ? (Color){90, 96, 108, 255} : (Color){70, 75, 85, 255});
    const char *label = "Done / next person";
    DrawText(label, (int)(done.x + (done.width - (float)MeasureText(label, 14)) / 2.0f),
             (int)done.y + 9, 14, RAYWHITE);
}

static void draw_manual_connect(const NetClientView *view, const CanvasScreen *screen)
{
    DrawRectangle(SIDEBAR_WIDTH + 12, 12, 344, 136, (Color){32, 34, 38, 235});
    DrawText(view->status_message, SIDEBAR_WIDTH + 24, 24, 20, RAYWHITE);
    DrawText("Press R to search again", SIDEBAR_WIDTH + 24, 52, 16, LIGHTGRAY);
    DrawText("or type the server's IP:", SIDEBAR_WIDTH + 24, 82, 14, LIGHTGRAY);

    Rectangle field = server_ip_field();
    DrawRectangleRec(field, (Color){45, 48, 54, 255});
    DrawRectangleLinesEx(field, 1.0f, screen->server_ip_focused ? SKYBLUE : DARKGRAY);
    bool empty = screen->server_ip[0] == '\0';
    DrawText(empty ? "e.g. 192.168.1.10" : screen->server_ip, (int)field.x + 8,
             (int)field.y + 9, 14, empty ? GRAY : RAYWHITE);

    Rectangle button = connect_button();
    DrawRectangleRec(button, (Color){64, 105, 150, 255});
    DrawText("Connect", (int)button.x + 28, (int)button.y + 9, 14, RAYWHITE);
}

static void draw_canvas_screen(const NetClient *client, const CanvasScreen *screen)
{
    const NetClientView *view = net_client_get_view(client);
    uint8_t palette_size = view->palette_size;
    if (palette_size == 0 || palette_size > PROTO_PALETTE_MAX)
    {
        palette_size = PROTO_PALETTE_MAX;
    }

    Vector2 mouse = GetMousePosition();
    Rectangle destination = canvas_destination(view, screen->zoom, screen->pan);
    bool has_canvas = screen->texture.id != 0 && view->canvas_width > 0 &&
                      view->canvas_height > 0;
    uint16_t x = 0;
    uint16_t y = 0;
    bool hovering = has_canvas && mouse_to_pixel(view, destination, mouse, &x, &y);
    if (has_canvas)
    {
        DrawTexturePro(screen->texture,
                       (Rectangle){0, 0, (float)view->canvas_width, (float)view->canvas_height},
                       destination, (Vector2){0, 0}, 0.0f, WHITE);
        if (screen->show_grid)
        {
            draw_grid(view, destination);
        }
        if (hovering)
        {
            draw_hover_preview(client, view, destination, x, y, screen->selected_color,
                               palette_color(screen->selected_color));
        }
        draw_other_cursors(client, view, destination);
    }

    draw_sidebar(view, screen, palette_size);

    if (hovering)
    {
        draw_pixel_position(x, y);
    }

    if (manual_connect_visible(view))
    {
        draw_manual_connect(view, screen);
    }
    else if (!has_canvas)
    {
        DrawText(view->status_message, SIDEBAR_WIDTH + 24, 24, 20, RAYWHITE);
    }

    if (screen->notice_remaining > 0.0f && screen->notice[0] != '\0')
    {
        DrawText(screen->notice, SIDEBAR_WIDTH + 24, GetScreenHeight() - 48, 16, ORANGE);
    }

    admin_panel_draw(&screen->admin, admin_area());
}

static void draw_name_screen(const NameEntry *entry)
{
    int center_x = GetScreenWidth() / 2;
    int top = GetScreenHeight() / 2 - 110;

    const char *title = "Shared Canvas";
    DrawText(title, center_x - MeasureText(title, 40) / 2, top, 40, RAYWHITE);
    const char *prompt = "Type your name and press Enter";
    DrawText(prompt, center_x - MeasureText(prompt, 20) / 2, top + 64, 20, LIGHTGRAY);

    Rectangle box = {(float)(center_x - NAME_BOX_WIDTH / 2), (float)(top + 104),
                     NAME_BOX_WIDTH, NAME_BOX_HEIGHT};
    DrawRectangleRec(box, (Color){45, 48, 54, 255});
    DrawRectangleLinesEx(box, 2.0f, GOLD);
    DrawText(entry->text, (int)box.x + 14, (int)box.y + 12, 24, RAYWHITE);
    if ((int)(GetTime() * 2.0) % 2 == 0)
    {
        int caret_x = (int)box.x + 16 + MeasureText(entry->text, 24);
        DrawRectangle(caret_x, (int)box.y + 10, 2, 28, RAYWHITE);
    }
    DrawText(TextFormat("%u / %u", (unsigned)strlen(entry->text), (unsigned)PROTO_NAME_MAX),
             (int)(box.x + box.width) - 44, (int)(box.y + box.height) + 6, 12, GRAY);

    if (entry->error[0] != '\0')
    {
        DrawText(entry->error, center_x - MeasureText(entry->error, 18) / 2, top + 178, 18,
                 ORANGE);
    }
    const char *hint = "Use the same name later to get your pixels back";
    DrawText(hint, center_x - MeasureText(hint, 14) / 2, top + 212, 14, GRAY);
}

int main(void)
{
    InitWindow(900, 640, "Shared Canvas");
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);

    NetClient *client = net_client_create();
    if (client == NULL)
    {
        CloseWindow();
        fprintf(stderr, "Failed to create the network client\n");
        return 1;
    }

    Screen current = SCREEN_NAME;
    NameEntry entry = {0};
    CanvasScreen canvas = {.selected_color = 3, .zoom = 1.0f, .show_grid = true};
    double last_active_time = GetTime();
    float fractional_ms = 0.0f;

    while (!WindowShouldClose())
    {
        float elapsed_ms = GetFrameTime() * 1000.0f + fractional_ms;
        uint32_t dt_ms = (uint32_t)elapsed_ms;
        fractional_ms = elapsed_ms - (float)dt_ms;
        net_client_poll(client, dt_ms);

        if (user_is_active())
        {
            last_active_time = GetTime();
        }
        bool idle = GetTime() - last_active_time >= IDLE_LOGOUT_SECONDS;

        if (current == SCREEN_NAME)
        {
            type_name(&entry);
            if (idle && entry.text[0] != '\0')
            {
                entry.text[0] = '\0';
                entry.error[0] = '\0';
            }
            if (IsKeyPressed(KEY_ENTER) && submit_name(client, &entry))
            {
                reset_canvas_screen(&canvas);
                current = SCREEN_CANVAS;
            }
        }
        else if (idle)
        {
            log_out(client, &current, &entry, "Logged out after a minute of no activity");
        }
        else
        {
            update_canvas_screen(client, &canvas, &current, &entry);
        }
        handle_events(client, &canvas, &current, &entry);

        BeginDrawing();
        ClearBackground((Color){32, 34, 38, 255});
        if (current == SCREEN_NAME)
        {
            draw_name_screen(&entry);
        }
        else
        {
            draw_canvas_screen(client, &canvas);
        }
        EndDrawing();
    }

    if (canvas.texture.id != 0)
    {
        UnloadTexture(canvas.texture);
    }
    if (canvas.image.data != NULL)
    {
        UnloadImage(canvas.image);
    }
    net_client_destroy(client);
    CloseWindow();
    return 0;
}
