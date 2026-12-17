#include "raylib.h"
#include "net_client.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SIDEBAR_WIDTH 200
#define PALETTE_COLUMNS 4
#define PALETTE_BUTTON_SIZE 32
#define PALETTE_SPACING 8
#define SERVER_IP_FIELD ((Rectangle){16, 174, 168, 28})
#define SERVER_CONNECT_BUTTON ((Rectangle){16, 208, 168, 26})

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

static Rectangle canvas_destination(const NetClientView *view, float zoom, Vector2 pan)
{
    Rectangle destination = {0};
    if (view == NULL || view->canvas_width == 0 || view->canvas_height == 0)
    {
        return destination;
    }

    float area_x = (float)SIDEBAR_WIDTH + 16.0f;
    float area_y = 16.0f;
    float area_width = (float)GetScreenWidth() - area_x - 16.0f;
    float area_height = (float)GetScreenHeight() - area_y - 16.0f;
    if (area_width <= 0.0f || area_height <= 0.0f)
    {
        return destination;
    }

    float scale_x = area_width / (float)view->canvas_width;
    float scale_y = area_height / (float)view->canvas_height;
    float scale = (scale_x < scale_y ? scale_x : scale_y) * zoom;
    destination.width = (float)view->canvas_width * scale;
    destination.height = (float)view->canvas_height * scale;
    destination.x = area_x + (area_width - destination.width) * 0.5f + pan.x;
    destination.y = area_y + (area_height - destination.height) * 0.5f + pan.y;
    return destination;
}

static Vector2 clamp_canvas_pan(const NetClientView *view, float zoom, Vector2 pan)
{
    Rectangle centered = canvas_destination(view, zoom, (Vector2){0});
    if (centered.width <= 0.0f || centered.height <= 0.0f)
    {
        return pan;
    }

    float area_x = (float)SIDEBAR_WIDTH + 16.0f;
    float area_y = 16.0f;
    float area_width = (float)GetScreenWidth() - area_x - 16.0f;
    float area_height = (float)GetScreenHeight() - area_y - 16.0f;
    float min_x = area_x;
    float max_x = area_x + area_width - centered.width;
    float min_y = area_y;
    float max_y = area_y + area_height - centered.height;

    if (centered.width > area_width)
    {
        min_x = area_x + area_width - centered.width;
        max_x = area_x;
    }
    if (centered.height > area_height)
    {
        min_y = area_y + area_height - centered.height;
        max_y = area_y;
    }

    float x = centered.x + pan.x;
    float y = centered.y + pan.y;
    if (x < min_x)
    {
        x = min_x;
    }
    else if (x > max_x)
    {
        x = max_x;
    }
    if (y < min_y)
    {
        y = min_y;
    }
    else if (y > max_y)
    {
        y = max_y;
    }

    pan.x = x - centered.x;
    pan.y = y - centered.y;
    return pan;
}

static Rectangle palette_button(int index, int vertical_offset)
{
    int column = index % PALETTE_COLUMNS;
    int row = index / PALETTE_COLUMNS;
    return (Rectangle){
        18.0f + (float)(column * (PALETTE_BUTTON_SIZE + PALETTE_SPACING)),
        178.0f + (float)vertical_offset +
            (float)(row * (PALETTE_BUTTON_SIZE + PALETTE_SPACING)),
        PALETTE_BUTTON_SIZE,
        PALETTE_BUTTON_SIZE
    };
}

static Color palette_color(uint8_t index)
{
    ProtoColor color = PROTO_DEFAULT_PALETTE[index];
    return (Color){color.r, color.g, color.b, 255};
}

static void connect_to_server(NetClient *client, const char *server_ip,
                              char *notice, size_t notice_size,
                              float *notice_remaining)
{
    if (server_ip[0] == '\0')
    {
        snprintf(notice, notice_size, "Enter a server IP first");
        *notice_remaining = 2.5f;
        return;
    }

    if (net_client_connect(client, server_ip, (uint16_t)PROTO_DEFAULT_TCP_PORT))
    {
        snprintf(notice, notice_size, "Connecting to %s:%u", server_ip,
                 (unsigned)PROTO_DEFAULT_TCP_PORT);
        *notice_remaining = 2.5f;
        return;
    }

    const NetClientView *view = net_client_get_view(client);
    snprintf(notice, notice_size, "%s",
             view != NULL && view->last_error[0] != '\0'
                 ? view->last_error
                 : "Could not start connection");
    *notice_remaining = 3.0f;
}

int main(void)
{
    InitWindow(900, 640, "Shared Canvas");
    SetTargetFPS(60);

    NetClient *client = net_client_create();
    if (client == NULL)
    {
        CloseWindow();
        fprintf(stderr, "Failed to create the network client\n");
        return 1;
    }
    bool show_manual_connect = false;
    if (!net_client_discover(client, 0))
    {
        show_manual_connect = true;
        const NetClientView *view = net_client_get_view(client);
        fprintf(stderr, "Server discovery failed: %s\n",
                view != NULL ? view->last_error : "unknown error");
    }

    Image canvas_image = {0};
    Texture2D canvas_texture = {0};
    uint8_t selected_color = 3;
    float zoom = 1.0f;
    Vector2 pan = {0};
    float fractional_ms = 0.0f;
    char notice[128] = "";
    float notice_remaining = 0.0f;
    char server_ip[16] = "";
    bool server_ip_focused = false;

    while (!WindowShouldClose())
    {
        float frame_time = GetFrameTime();
        float elapsed_ms = frame_time * 1000.0f + fractional_ms;
        uint32_t dt_ms = (uint32_t)elapsed_ms;
        fractional_ms = elapsed_ms - (float)dt_ms;

        const NetClientView *view = net_client_get_view(client);
        NetState previous_state = view != NULL ? view->state : NET_STATE_DISCONNECTED;
        net_client_poll(client, dt_ms);
        view = net_client_get_view(client);
        if (previous_state == NET_STATE_DISCOVERING && view != NULL &&
            view->state == NET_STATE_ERROR)
        {
            show_manual_connect = true;
            server_ip_focused = false;
        }
        update_canvas_texture(client, view, &canvas_image, &canvas_texture);
        int sidebar_offset = show_manual_connect ? 88 : 0;

        uint8_t palette_size = view != NULL ? view->palette_size : PROTO_PALETTE_MAX;
        if (palette_size == 0 || palette_size > PROTO_PALETTE_MAX)
        {
            palette_size = PROTO_PALETTE_MAX;
        }
        if (selected_color >= palette_size)
        {
            selected_color = 0;
        }

        pan = clamp_canvas_pan(view, zoom, pan);
        Vector2 mouse = GetMousePosition();
        Rectangle destination = canvas_destination(view, zoom, pan);

        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        {
            if (show_manual_connect && CheckCollisionPointRec(mouse, SERVER_IP_FIELD))
            {
                server_ip_focused = true;
            }
            else
            {
                server_ip_focused = false;
                if (show_manual_connect &&
                    CheckCollisionPointRec(mouse, SERVER_CONNECT_BUTTON))
                {
                    connect_to_server(client, server_ip, notice, sizeof(notice),
                                      &notice_remaining);
                }
            }
        }

        if (show_manual_connect && server_ip_focused)
        {
            int character = GetCharPressed();
            while (character > 0)
            {
                size_t length = strlen(server_ip);
                if (((character >= '0' && character <= '9') || character == '.') &&
                    length + 1u < sizeof(server_ip))
                {
                    server_ip[length] = (char)character;
                    server_ip[length + 1u] = '\0';
                }
                character = GetCharPressed();
            }

            if (IsKeyPressed(KEY_BACKSPACE))
            {
                size_t length = strlen(server_ip);
                if (length > 0)
                {
                    server_ip[length - 1u] = '\0';
                }
            }
            if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER))
            {
                server_ip_focused = false;
                connect_to_server(client, server_ip, notice, sizeof(notice),
                                  &notice_remaining);
            }
        }

        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        {
            bool selected_palette = false;
            for (int i = 0; i < palette_size; i++)
            {
                if (CheckCollisionPointRec(mouse, palette_button(i, sidebar_offset)))
                {
                    selected_color = (uint8_t)i;
                    selected_palette = true;
                    break;
                }
            }

            if (!selected_palette && view != NULL &&
                view->state == NET_STATE_CONNECTED &&
                mouse.x >= SIDEBAR_WIDTH &&
                destination.width > 0.0f && destination.height > 0.0f &&
                CheckCollisionPointRec(mouse, destination))
            {
                uint16_t x = (uint16_t)(((mouse.x - destination.x) /
                                         destination.width) * view->canvas_width);
                uint16_t y = (uint16_t)(((mouse.y - destination.y) /
                                         destination.height) * view->canvas_height);
                if (!net_client_send_pixel(client, x, y, selected_color))
                {
                    snprintf(notice, sizeof(notice), "%s", view->status_message);
                    notice_remaining = 2.5f;
                }
            }
        }

        if (view != NULL && view->state == NET_STATE_CONNECTED &&
            mouse.x >= SIDEBAR_WIDTH &&
            CheckCollisionPointRec(mouse, destination))
        {
            float wheel = GetMouseWheelMove();
            if (wheel > 0.0f)
            {
                zoom *= 1.2f;
            }
            else if (wheel < 0.0f)
            {
                zoom /= 1.2f;
            }
            if (zoom < 1.0f)
            {
                zoom = 1.0f;
                pan = (Vector2){0};
            }
            if (zoom > 12.0f)
            {
                zoom = 12.0f;
            }
        }
        if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT))
        {
            Vector2 delta = GetMouseDelta();
            pan.x += delta.x;
            pan.y += delta.y;
        }
        pan = clamp_canvas_pan(view, zoom, pan);

        NetEvent event;
        while (net_client_pop_event(client, &event))
        {
            if (event.type == NET_EVENT_PLACE_REJECT)
            {
                snprintf(notice, sizeof(notice), "%s",
                         proto_reject_reason_str(event.data.reject.reason));
                notice_remaining = 2.5f;
            }
        }
        if (notice_remaining > 0.0f)
        {
            notice_remaining -= frame_time;
        }

        BeginDrawing();
        ClearBackground((Color){32, 34, 38, 255});

        if (canvas_texture.id != 0 && view != NULL &&
            view->canvas_width > 0 && view->canvas_height > 0)
        {
            destination = canvas_destination(view, zoom, pan);
            DrawTexturePro(canvas_texture,
                           (Rectangle){0, 0, (float)view->canvas_width, (float)view->canvas_height},
                           destination, (Vector2){0, 0}, 0.0f, WHITE);
        }
        else
        {
            DrawText(view != NULL ? view->status_message : "Waiting for canvas...",
                     SIDEBAR_WIDTH + 24, 24, 20, RAYWHITE);
        }

        DrawRectangle(0, 0, SIDEBAR_WIDTH, GetScreenHeight(), (Color){45, 48, 54, 255});

        DrawText("Shared Canvas", 16, 16, 20, RAYWHITE);
        DrawText("Connection", 16, 52, 16, LIGHTGRAY);
        DrawText(view != NULL ? net_state_str(view->state) : "Unavailable",
                 16, 74, 16, view != NULL && view->state == NET_STATE_CONNECTED ? GREEN : YELLOW);
        DrawText(TextFormat("Server: %s", view != NULL && view->server_ip[0] != '\0'
                                                ? view->server_ip : "-"),
                 16, 96, 12, RAYWHITE);
        DrawText(TextFormat("Client ID: %u",
                            (unsigned)(view != NULL ? view->client_id : 0)),
                 16, 112, 12, RAYWHITE);
        DrawText(TextFormat("Canvas: %u x %u",
                            (unsigned)(view != NULL ? view->canvas_width : 0),
                            (unsigned)(view != NULL ? view->canvas_height : 0)),
                 16, 128, 12, RAYWHITE);

        if (show_manual_connect)
        {
            DrawText("Server IPv4", 16, 150, 13, LIGHTGRAY);
            DrawRectangleRec(SERVER_IP_FIELD, (Color){28, 30, 34, 255});
            DrawRectangleLinesEx(SERVER_IP_FIELD, 1.0f,
                                 server_ip_focused ? SKYBLUE : DARKGRAY);
            DrawText(server_ip[0] != '\0' ? server_ip : "e.g. 192.168.1.10",
                     (int)SERVER_IP_FIELD.x + 6, (int)SERVER_IP_FIELD.y + 7, 12,
                     server_ip[0] != '\0' ? RAYWHITE : GRAY);
            DrawRectangleRec(SERVER_CONNECT_BUTTON, (Color){64, 105, 150, 255});
            DrawText("Connect (TCP 7777)", (int)SERVER_CONNECT_BUTTON.x + 18,
                     (int)SERVER_CONNECT_BUTTON.y + 6, 12, RAYWHITE);
        }

        DrawText("Palette", 16, 154 + sidebar_offset, 16, LIGHTGRAY);
        for (int i = 0; i < palette_size; i++)
        {
            Rectangle button = palette_button(i, sidebar_offset);
            DrawRectangleRec(button, palette_color((uint8_t)i));
            if (selected_color == i)
            {
                DrawRectangleLines((int)button.x - 2, (int)button.y - 2,
                                   (int)button.width + 4, (int)button.height + 4, GOLD);
            }
            DrawText(TextFormat("%d", i), (int)button.x + 11, (int)button.y + 9,
                     14, i < 2 ? BLACK : WHITE);
        }

        DrawText("Cooldown", 16, 350 + sidebar_offset, 16, LIGHTGRAY);
        uint32_t cooldown = view != NULL ? view->cooldown_remaining_ms : 0;
        uint32_t cooldown_duration = view != NULL ? view->cooldown_duration_ms : 0;
        DrawText(view != NULL && view->state == NET_STATE_CONNECTED
                     ? TextFormat("%.1f s", (double)cooldown / 1000.0)
                     : "--",
                 16, 372 + sidebar_offset, 14, RAYWHITE);
        DrawRectangle(16, 394 + sidebar_offset, 164, 10, DARKGRAY);
        if (cooldown > 0 && cooldown_duration > 0)
        {
            float fraction = (float)cooldown / (float)cooldown_duration;
            if (fraction > 1.0f)
            {
                fraction = 1.0f;
            }
            DrawRectangle(16, 394 + sidebar_offset,
                          (int)(164.0f * fraction), 10, ORANGE);
        }
        DrawText("Left-click: place pixel", 16, 430 + sidebar_offset, 11, LIGHTGRAY);
        DrawText("Wheel: zoom  Right-drag: pan", 16, 446 + sidebar_offset, 11, LIGHTGRAY);
        DrawText("R: retry discovery", 16, 462 + sidebar_offset, 11, LIGHTGRAY);

        if (canvas_texture.id != 0 && view != NULL &&
            view->canvas_width > 0 && view->canvas_height > 0 &&
            view->state == NET_STATE_CONNECTED &&
            mouse.x >= SIDEBAR_WIDTH &&
            CheckCollisionPointRec(mouse, destination))
        {
            uint16_t x = (uint16_t)(((mouse.x - destination.x) /
                                     destination.width) * view->canvas_width);
            uint16_t y = (uint16_t)(((mouse.y - destination.y) /
                                     destination.height) * view->canvas_height);
            DrawText(TextFormat("Pixel: %u, %u", (unsigned)x, (unsigned)y),
                     SIDEBAR_WIDTH + 16, GetScreenHeight() - 24, 14, RAYWHITE);
        }

        if (notice_remaining > 0.0f && notice[0] != '\0')
        {
            DrawText(notice, SIDEBAR_WIDTH + 24, GetScreenHeight() - 48, 16, ORANGE);
        }
        EndDrawing();

        if (IsKeyPressed(KEY_R) && !server_ip_focused &&
            view != NULL && view->state != NET_STATE_CONNECTED)
        {
            if (net_client_discover(client, 0))
            {
                show_manual_connect = false;
                server_ip_focused = false;
            }
            else
            {
                show_manual_connect = true;
                snprintf(notice, sizeof(notice), "%s", view->last_error);
                notice_remaining = 2.5f;
            }
        }
    }

    if (canvas_texture.id != 0)
    {
        UnloadTexture(canvas_texture);
    }
    if (canvas_image.data != NULL)
    {
        UnloadImage(canvas_image);
    }
    net_client_destroy(client);
    CloseWindow();
    return 0;
}
