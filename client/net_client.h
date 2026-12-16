/*
   Non-blocking TCP client networking module and GUI-facing API.

   Safe to include alongside "raylib.h" on Windows, macOS, and Linux:
   this header never includes OS socket headers (<winsock2.h> / <windows.h>).
*/
#ifndef NET_CLIENT_H
#define NET_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"

/* Opaque client networking handle */
typedef struct NetClient NetClient;

/* Connection lifecycle states */
typedef enum
{
    NET_STATE_DISCONNECTED = 0, // Not connected (initial state or after disconnect)
    NET_STATE_DISCOVERING,      // Broadcasting UDP probes to find server on LAN
    NET_STATE_CONNECTING,       // Non-blocking TCP connect in progress
    NET_STATE_HANDSHAKING,      // Sent MSG_HELLO, waiting for MSG_WELCOME
    NET_STATE_SYNCING,          // Received MSG_WELCOME, waiting for MSG_CANVAS_SNAPSHOT
    NET_STATE_CONNECTED,        // Fully synced; ready to place pixels & receive updates
    NET_STATE_ERROR             // Connection failed or dropped unexpectedly
} NetState;

/* Discrete events queued for optional consumption by the GUI */
typedef enum
{
    NET_EVENT_NONE = 0,
    NET_EVENT_SERVER_FOUND,      // Autodiscovery found a server (starting TCP connect)
    NET_EVENT_CONNECTED,         // Handshake complete (client_id assigned)
    NET_EVENT_SNAPSHOT_RECEIVED, // Initial (or full) canvas snapshot loaded
    NET_EVENT_PIXEL_UPDATE,      // A pixel on the canvas changed
    NET_EVENT_PLACE_ACK,         // Our pixel placement was accepted; cooldown started
    NET_EVENT_PLACE_REJECT,      // Our pixel placement was rejected (see reason/remaining_ms)
    NET_EVENT_DISCONNECTED,      // Server closed the connection
    NET_EVENT_ERROR              // Network or protocol error occurred
} NetEventType;

typedef struct
{
    NetEventType type;
    union
    {
        struct
        {
            char server_ip[64];
            uint16_t tcp_port;
        } discovered;
        struct
        {
            uint32_t client_id;
            uint16_t canvas_width;
            uint16_t canvas_height;
            uint32_t cooldown_ms;
        } connected;
        struct
        {
            uint16_t width;
            uint16_t height;
        } snapshot;
        struct
        {
            uint16_t x;
            uint16_t y;
            uint8_t color;
            uint32_t placed_by_client_id;
        } pixel;
        struct
        {
            uint32_t cooldown_ms;
        } ack;
        struct
        {
            uint8_t reason;
            uint32_t remaining_ms;
        } reject;
    } data;
} NetEvent;

/* Read-only snapshot of client networking state for the GUI */
typedef struct
{
    NetState state;
    uint32_t client_id;

    char server_ip[64];
    uint16_t tcp_port;

    uint16_t canvas_width;
    uint16_t canvas_height;
    const uint8_t *canvas_pixels; // Row-major palette indices [y * width + x], NULL until synced
    bool canvas_dirty;            // Set true whenever snapshot or pixel update modifies canvas
    uint8_t palette_size;

    uint32_t cooldown_duration_ms;  // Server's default cooldown duration
    uint32_t cooldown_remaining_ms; // Live countdown (decremented automatically by net_client_poll) */

    char status_message[128]; // Human-readable status for HUD
    char last_error[128];     // Non-empty when state == NET_STATE_ERROR
} NetClientView;

/* Create / destroy client networking instance (initializes platform sockets) */
NetClient *net_client_create(void);
void net_client_destroy(NetClient *nc);

/*
   Broadcast UDP discovery probes on the LAN and automatically connect over TCP
   once a server replies. Pass discovery_port == 0 to use PROTO_DEFAULT_DISCOVERY_PORT (7779).
   Non-blocking: driven by net_client_poll().
 */
bool net_client_discover(NetClient *nc, uint16_t discovery_port);

/*
   Start a non-blocking TCP connection to host:port (IPv4 address or hostname).
   Safe to call again after disconnect or error to reconnect.
   Returns false only on immediate argument/socket-creation failure.
 */
bool net_client_connect(NetClient *nc, const char *host, uint16_t port);

/* Gracefully close the current connection and return to NET_STATE_DISCONNECTED */
void net_client_disconnect(NetClient *nc);

/*
   Advance networking state machine, flush outgoing queue, read incoming messages,
   update canvas state, and tick cooldown/connection timers.
   Non-blocking: call once per frame from the GUI main loop with elapsed milliseconds.
 */
void net_client_poll(NetClient *nc, uint32_t dt_ms);

/*
   Queue a pixel placement request to the server.
   Returns false if not in NET_STATE_CONNECTED, coordinates/color are out of bounds,
   or the outgoing queue is full.
 */
bool net_client_send_pixel(NetClient *nc, uint16_t x, uint16_t y, uint8_t color);

/* Read-only access to the client state & local canvas buffer */
const NetClientView *net_client_get_view(const NetClient *nc);

/* Reset view->canvas_dirty after the GUI finishes re-uploading/rendering the canvas */
void net_client_clear_dirty(NetClient *nc);

/* Convenience helper to read a single pixel color index with bounds checking */
bool net_client_get_pixel(const NetClient *nc, uint16_t x, uint16_t y, uint8_t *out_color);

/*
   Pop the oldest pending NetEvent (optional for GUI).
   Returns true if an event was written to *out_event, false if the queue is empty.
 */
bool net_client_pop_event(NetClient *nc, NetEvent *out_event);

/* Human-readable label for a NetState (useful for HUD display) */
const char *net_state_str(NetState state);

#endif
