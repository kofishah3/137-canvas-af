#include "raylib.h"
#include "net_client.h"

#include <stdint.h>
#include <stdio.h>

#define SIDEBAR_WIDTH 200
#define PALETTE_COLUMNS 4
#define PALETTE_BUTTON_SIZE 32
#define PALETTE_SPACING 8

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
    if (!net_client_discover(client, 0))
    {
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

    while (!WindowShouldClose())
    {
        float frame_time = GetFrameTime();
        float elapsed_ms = frame_time * 1000.0f + fractional_ms;
        uint32_t dt_ms = (uint32_t)elapsed_ms;
        fractional_ms = elapsed_ms - (float)dt_ms;

        net_client_poll(client, dt_ms);
        const NetClientView *view = net_client_get_view(client);
        update_canvas_texture(client, view, &canvas_image, &canvas_texture);

        uint8_t palette_size = view != NULL ? view->palette_size : PROTO_PALETTE_MAX;
        if (palette_size == 0 || palette_size > PROTO_PALETTE_MAX)
        {
            palette_size = PROTO_PALETTE_MAX;
        }
        if (selected_color >= palette_size)
        {
            selected_color = 0;
        }

        Vector2 mouse = GetMousePosition();
        Rectangle destination = canvas_destination(view, zoom, pan);

        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        {
            bool selected_palette = false;
            for (int i = 0; i < palette_size; i++)
            {
                if (CheckCollisionPointRec(mouse, palette_button(i)))
                {
                    selected_color = (uint8_t)i;
                    selected_palette = true;
                    break;
                }
            }

            if (!selected_palette && view != NULL &&
                view->state == NET_STATE_CONNECTED &&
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

        DrawText("Palette", 16, 154, 16, LIGHTGRAY);
        for (int i = 0; i < palette_size; i++)
        {
            Rectangle button = palette_button(i);
            DrawRectangleRec(button, palette_color((uint8_t)i));
            if (selected_color == i)
            {
                DrawRectangleLines((int)button.x - 2, (int)button.y - 2,
                                   (int)button.width + 4, (int)button.height + 4, GOLD);
            }
            DrawText(TextFormat("%d", i), (int)button.x + 11, (int)button.y + 9,
                     14, i < 2 ? BLACK : WHITE);
        }

        DrawText("Cooldown", 16, 350, 16, LIGHTGRAY);
        uint32_t cooldown = view != NULL ? view->cooldown_remaining_ms : 0;
        uint32_t cooldown_duration = view != NULL ? view->cooldown_duration_ms : 0;
        DrawText(view != NULL && view->state == NET_STATE_CONNECTED
                     ? TextFormat("%.1f s", (double)cooldown / 1000.0)
                     : "--",
                 16, 372, 14, RAYWHITE);
        DrawRectangle(16, 394, 164, 10, DARKGRAY);
        if (cooldown > 0 && cooldown_duration > 0)
        {
            float fraction = (float)cooldown / (float)cooldown_duration;
            if (fraction > 1.0f)
            {
                fraction = 1.0f;
            }
            DrawRectangle(16, 394, (int)(164.0f * fraction), 10, ORANGE);
        }
        DrawText("Left-click: place pixel", 16, 430, 11, LIGHTGRAY);
        DrawText("Wheel: zoom  Right-drag: pan", 16, 446, 11, LIGHTGRAY);
        DrawText("R: retry discovery", 16, 462, 11, LIGHTGRAY);

        if (canvas_texture.id != 0 && view != NULL &&
            view->canvas_width > 0 && view->canvas_height > 0)
        {
            destination = canvas_destination(view, zoom, pan);
            DrawTexturePro(canvas_texture,
                           (Rectangle){0, 0, (float)view->canvas_width, (float)view->canvas_height},
                           destination, (Vector2){0, 0}, 0.0f, WHITE);
            if (view->state == NET_STATE_CONNECTED &&
                CheckCollisionPointRec(mouse, destination))
            {
                uint16_t x = (uint16_t)(((mouse.x - destination.x) /
                                         destination.width) * view->canvas_width);
                uint16_t y = (uint16_t)(((mouse.y - destination.y) /
                                         destination.height) * view->canvas_height);
                DrawText(TextFormat("Pixel: %u, %u", (unsigned)x, (unsigned)y),
                         SIDEBAR_WIDTH + 16, GetScreenHeight() - 24, 14, RAYWHITE);
            }
        }
        else
        {
            DrawText(view != NULL ? view->status_message : "Waiting for canvas...",
                     SIDEBAR_WIDTH + 24, 24, 20, RAYWHITE);
        }

        if (notice_remaining > 0.0f && notice[0] != '\0')
        {
            DrawText(notice, SIDEBAR_WIDTH + 24, GetScreenHeight() - 48, 16, ORANGE);
        }
        EndDrawing();

        if (IsKeyPressed(KEY_R) && view != NULL && view->state != NET_STATE_CONNECTED)
        {
            if (!net_client_discover(client, 0))
            {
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
