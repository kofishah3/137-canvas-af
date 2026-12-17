#ifndef ADMIN_PANEL_H
#define ADMIN_PANEL_H

#include <stdbool.h>
#include <stdint.h>

#include "raylib.h"
#include "net_client.h"

typedef enum
{
    ADMIN_PANEL_CLOSED,
    ADMIN_PANEL_LOCKED,
    ADMIN_PANEL_CHECKING,
    ADMIN_PANEL_UNLOCKED
} AdminPanelStage;

typedef struct
{
    AdminPanelStage stage;
    char pin[PROTO_PIN_MAX + 1];
    uint8_t pixel_budget;
    uint32_t refill_ms;
    bool confirm_clear;
    char message[96];
    bool message_is_error;
} AdminPanel;

bool admin_panel_shortcut_pressed(void);
void admin_panel_open(AdminPanel *panel, const NetClientView *view);
void admin_panel_close(AdminPanel *panel);
void admin_panel_forget(AdminPanel *panel);
bool admin_panel_is_open(const AdminPanel *panel);
void admin_panel_update(AdminPanel *panel, NetClient *client, Rectangle area);
void admin_panel_on_result(AdminPanel *panel, const ProtoAdminReply *reply,
                           const NetClientView *view);
void admin_panel_draw(const AdminPanel *panel, Rectangle area);
const char *refill_text(uint32_t refill_ms);

#endif
