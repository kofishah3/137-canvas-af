#include "raylib.h"
#include "admin_panel.h"

#include <stdio.h>
#include <string.h>

#define PANEL_WIDTH 400
#define PANEL_HEIGHT 330
#define MAX_PANEL_BUDGET 99u

static const uint32_t REFILL_STEPS_MS[] = {
    0, 500, 1000, 2000, 3000, 5000, 10000, 15000, 30000, 60000, 120000, 300000, 600000,
};
#define REFILL_STEP_COUNT (sizeof(REFILL_STEPS_MS) / sizeof(REFILL_STEPS_MS[0]))

static Rectangle panel_rect(Rectangle area)
{
    return (Rectangle){
        area.x + (area.width - PANEL_WIDTH) / 2.0f,
        area.y + (area.height - PANEL_HEIGHT) / 2.0f,
        PANEL_WIDTH,
        PANEL_HEIGHT
    };
}

static Rectangle panel_spot(Rectangle area, float x, float y, float width, float height)
{
    Rectangle panel = panel_rect(area);
    return (Rectangle){panel.x + x, panel.y + y, width, height};
}

static Rectangle pin_field(Rectangle area) { return panel_spot(area, 24, 92, 220, 36); }
static Rectangle unlock_button(Rectangle area) { return panel_spot(area, 256, 92, 120, 36); }
static Rectangle budget_minus(Rectangle area) { return panel_spot(area, 232, 70, 32, 28); }
static Rectangle budget_plus(Rectangle area) { return panel_spot(area, 344, 70, 32, 28); }
static Rectangle refill_minus(Rectangle area) { return panel_spot(area, 232, 112, 32, 28); }
static Rectangle refill_plus(Rectangle area) { return panel_spot(area, 344, 112, 32, 28); }
static Rectangle apply_button(Rectangle area) { return panel_spot(area, 24, 160, 352, 34); }
static Rectangle clear_button(Rectangle area) { return panel_spot(area, 24, 204, 352, 34); }
static Rectangle close_button(Rectangle area) { return panel_spot(area, 276, 284, 100, 30); }

const char *refill_text(uint32_t refill_ms)
{
    if (refill_ms == 0)
    {
        return "no wait";
    }
    if (refill_ms % 1000 == 0)
    {
        return TextFormat("%u s", (unsigned)(refill_ms / 1000));
    }
    return TextFormat("%.1f s", (double)refill_ms / 1000.0);
}

static void say(AdminPanel *panel, const char *text, bool is_error)
{
    snprintf(panel->message, sizeof(panel->message), "%s", text);
    panel->message_is_error = is_error;
}

static void load_rules(AdminPanel *panel, const NetClientView *view)
{
    panel->pixel_budget = view->pixel_budget > 0 ? view->pixel_budget : 1;
    panel->refill_ms = view->refill_ms;
}

bool admin_panel_shortcut_pressed(void)
{
    bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    return ctrl && shift && IsKeyPressed(KEY_A);
}

void admin_panel_open(AdminPanel *panel, const NetClientView *view)
{
    panel->stage = panel->pin[0] != '\0' ? ADMIN_PANEL_UNLOCKED : ADMIN_PANEL_LOCKED;
    panel->confirm_clear = false;
    panel->message[0] = '\0';
    load_rules(panel, view);
}

void admin_panel_close(AdminPanel *panel)
{
    panel->stage = ADMIN_PANEL_CLOSED;
    panel->confirm_clear = false;
}

void admin_panel_forget(AdminPanel *panel)
{
    memset(panel, 0, sizeof(*panel));
}

bool admin_panel_is_open(const AdminPanel *panel)
{
    return panel->stage != ADMIN_PANEL_CLOSED;
}

static void send_request(AdminPanel *panel, NetClient *client, uint8_t action)
{
    ProtoAdmin request = {
        .action = action,
        .pixel_budget = panel->pixel_budget,
        .refill_ms = panel->refill_ms,
    };
    snprintf(request.pin, sizeof(request.pin), "%s", panel->pin);
    if (!net_client_send_admin(client, &request))
    {
        say(panel, "Not connected to the server", true);
    }
}

static void type_pin(AdminPanel *panel)
{
    size_t len = strlen(panel->pin);
    int key = GetCharPressed();
    while (key > 0)
    {
        if (key >= '0' && key <= '9' && len < PROTO_PIN_MAX)
        {
            panel->pin[len++] = (char)key;
            panel->pin[len] = '\0';
        }
        key = GetCharPressed();
    }
    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && len > 0)
    {
        panel->pin[len - 1] = '\0';
    }
}

static void unlock(AdminPanel *panel, NetClient *client)
{
    if (!proto_pin_is_valid(panel->pin))
    {
        say(panel, TextFormat("The PIN is %u to %u digits", (unsigned)PROTO_PIN_MIN,
                              (unsigned)PROTO_PIN_MAX),
            true);
        return;
    }
    panel->stage = ADMIN_PANEL_CHECKING;
    say(panel, "Checking...", false);
    send_request(panel, client, ADMIN_CHECK_PIN);
}

static uint32_t next_refill_step(uint32_t refill_ms, bool up)
{
    if (up)
    {
        for (size_t i = 0; i < REFILL_STEP_COUNT; i++)
        {
            if (REFILL_STEPS_MS[i] > refill_ms)
            {
                return REFILL_STEPS_MS[i];
            }
        }
        return REFILL_STEPS_MS[REFILL_STEP_COUNT - 1];
    }
    for (size_t i = REFILL_STEP_COUNT; i > 0; i--)
    {
        if (REFILL_STEPS_MS[i - 1] < refill_ms)
        {
            return REFILL_STEPS_MS[i - 1];
        }
    }
    return 0;
}

static bool clicked(Rectangle button)
{
    return IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
           CheckCollisionPointRec(GetMousePosition(), button);
}

static void update_rules(AdminPanel *panel, NetClient *client, Rectangle area)
{
    if (clicked(budget_minus(area)) && panel->pixel_budget > 1)
    {
        panel->pixel_budget--;
    }
    if (clicked(budget_plus(area)) && panel->pixel_budget < MAX_PANEL_BUDGET)
    {
        panel->pixel_budget++;
    }
    if (clicked(refill_minus(area)))
    {
        panel->refill_ms = next_refill_step(panel->refill_ms, false);
    }
    if (clicked(refill_plus(area)))
    {
        panel->refill_ms = next_refill_step(panel->refill_ms, true);
    }
    if (clicked(apply_button(area)))
    {
        send_request(panel, client, ADMIN_SET_RULES);
    }

    if (clicked(clear_button(area)))
    {
        if (panel->confirm_clear)
        {
            panel->confirm_clear = false;
            send_request(panel, client, ADMIN_CLEAR_CANVAS);
        }
        else
        {
            panel->confirm_clear = true;
        }
    }
    else if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
    {
        panel->confirm_clear = false;
    }
}

void admin_panel_update(AdminPanel *panel, NetClient *client, Rectangle area)
{
    if (IsKeyPressed(KEY_ESCAPE) || clicked(close_button(area)))
    {
        admin_panel_close(panel);
        return;
    }

    if (panel->stage == ADMIN_PANEL_LOCKED)
    {
        type_pin(panel);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER) || clicked(unlock_button(area)))
        {
            unlock(panel, client);
        }
    }
    else if (panel->stage == ADMIN_PANEL_UNLOCKED)
    {
        update_rules(panel, client, area);
    }
}

void admin_panel_on_result(AdminPanel *panel, const ProtoAdminReply *reply,
                           const NetClientView *view)
{
    if (reply->result == ADMIN_WRONG_PIN || reply->result == ADMIN_DISABLED)
    {
        panel->pin[0] = '\0';
        panel->stage = admin_panel_is_open(panel) ? ADMIN_PANEL_LOCKED : ADMIN_PANEL_CLOSED;
        say(panel,
            reply->result == ADMIN_WRONG_PIN
                ? "Wrong PIN"
                : "Admin settings are off (start the server with -a PIN)",
            true);
        return;
    }
    if (reply->result == ADMIN_BAD_RULES)
    {
        say(panel, "Those settings are out of range", true);
        return;
    }

    if (reply->action == ADMIN_CHECK_PIN)
    {
        if (panel->stage == ADMIN_PANEL_CHECKING)
        {
            panel->stage = ADMIN_PANEL_UNLOCKED;
        }
        load_rules(panel, view);
        say(panel, "", false);
    }
    else if (reply->action == ADMIN_SET_RULES)
    {
        say(panel,
            TextFormat("Saved: %u pixel(s), one back every %s", (unsigned)panel->pixel_budget,
                       refill_text(panel->refill_ms)),
            false);
    }
    else if (reply->action == ADMIN_CLEAR_CANVAS)
    {
        say(panel, "The canvas was cleared", false);
    }
}

static void draw_button(Rectangle button, const char *label, Color color)
{
    bool hovered = CheckCollisionPointRec(GetMousePosition(), button);
    DrawRectangleRec(button, hovered ? ColorBrightness(color, 0.15f) : color);
    int label_width = MeasureText(label, 14);
    DrawText(label, (int)(button.x + (button.width - (float)label_width) / 2.0f),
             (int)(button.y + (button.height - 14.0f) / 2.0f), 14, RAYWHITE);
}

static void draw_stepper(Rectangle area, const char *label, const char *value, float y,
                         Rectangle minus, Rectangle plus)
{
    Rectangle panel = panel_rect(area);
    DrawText(label, (int)panel.x + 24, (int)(panel.y + y + 7), 16, LIGHTGRAY);
    draw_button(minus, "-", (Color){70, 75, 85, 255});
    draw_button(plus, "+", (Color){70, 75, 85, 255});
    int value_width = MeasureText(value, 18);
    float middle = (minus.x + minus.width + plus.x) / 2.0f;
    DrawText(value, (int)(middle - (float)value_width / 2.0f), (int)(panel.y + y + 5), 18,
             RAYWHITE);
}

static void draw_locked(const AdminPanel *panel, Rectangle area)
{
    Rectangle rect = panel_rect(area);
    DrawText("Enter the admin PIN", (int)rect.x + 24, (int)rect.y + 64, 16, LIGHTGRAY);

    Rectangle field = pin_field(area);
    DrawRectangleRec(field, (Color){32, 34, 38, 255});
    DrawRectangleLinesEx(field, 1.0f, SKYBLUE);
    char stars[PROTO_PIN_MAX + 1];
    size_t len = strlen(panel->pin);
    memset(stars, '*', len);
    stars[len] = '\0';
    DrawText(stars, (int)field.x + 12, (int)field.y + 9, 22, RAYWHITE);
    if (panel->stage == ADMIN_PANEL_LOCKED && (int)(GetTime() * 2.0) % 2 == 0)
    {
        int caret_x = (int)field.x + 14 + MeasureText(stars, 22);
        DrawRectangle(caret_x, (int)field.y + 8, 2, 20, RAYWHITE);
    }
    draw_button(unlock_button(area), "Unlock", (Color){64, 105, 150, 255});
    DrawText("Enter: unlock   Esc: close", (int)rect.x + 24, (int)rect.y + 140, 12, GRAY);
}

static void draw_unlocked(const AdminPanel *panel, Rectangle area)
{
    draw_stepper(area, "Pixel budget", TextFormat("%u", (unsigned)panel->pixel_budget), 70,
                 budget_minus(area), budget_plus(area));
    draw_stepper(area, "One pixel back every", refill_text(panel->refill_ms), 112, refill_minus(area),
                 refill_plus(area));
    draw_button(apply_button(area), "Apply to everyone (refills all budgets)",
                (Color){64, 105, 150, 255});
    draw_button(clear_button(area),
                panel->confirm_clear ? "Click again to clear the whole canvas" : "Clear canvas",
                panel->confirm_clear ? (Color){190, 60, 50, 255} : (Color){120, 50, 45, 255});
}

void admin_panel_draw(const AdminPanel *panel, Rectangle area)
{
    if (!admin_panel_is_open(panel))
    {
        return;
    }
    DrawRectangleRec(area, (Color){0, 0, 0, 140});
    Rectangle rect = panel_rect(area);
    DrawRectangleRec(rect, (Color){45, 48, 54, 255});
    DrawRectangleLinesEx(rect, 2.0f, GOLD);
    DrawText("Admin settings", (int)rect.x + 24, (int)rect.y + 22, 22, RAYWHITE);

    if (panel->stage == ADMIN_PANEL_UNLOCKED)
    {
        draw_unlocked(panel, area);
    }
    else
    {
        draw_locked(panel, area);
    }

    if (panel->message[0] != '\0')
    {
        DrawText(panel->message, (int)rect.x + 24, (int)rect.y + 254, 14,
                 panel->message_is_error ? ORANGE : GREEN);
    }
    draw_button(close_button(area), "Close", (Color){70, 75, 85, 255});
}
