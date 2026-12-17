#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/protocol.h"
#include "clock.h"
#include "game.h"
#include "net_server.h"

#define DEFAULT_CANVAS_FILE "canvas.bin"
#define SAVE_INTERVAL_MS 5000u

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

typedef struct
{
    uint32_t cooldown_ms;
    uint8_t pixel_budget;
    const char *canvas_file;
    const char *admin_pin;
} ServerOptions;

static bool parse_number(const char *text, unsigned long min, unsigned long max,
                         unsigned long *out)
{
    char *end = NULL;
    unsigned long number = strtoul(text, &end, 10);
    if (end == text || *end != '\0' || number < min || number > max)
    {
        return false;
    }
    *out = number;
    return true;
}

static bool parse_args(int argc, char **argv, ServerOptions *options)
{
    for (int i = 1; i < argc; i += 2)
    {
        if (i + 1 >= argc)
        {
            return false;
        }
        const char *flag = argv[i];
        const char *value = argv[i + 1];
        unsigned long number = 0;

        if (strcmp(flag, "-c") == 0 && parse_number(value, 0, UINT32_MAX, &number))
        {
            options->cooldown_ms = (uint32_t)number;
        }
        else if (strcmp(flag, "-p") == 0 && parse_number(value, 1, UINT8_MAX, &number))
        {
            options->pixel_budget = (uint8_t)number;
        }
        else if (strcmp(flag, "-f") == 0)
        {
            options->canvas_file = value;
        }
        else if (strcmp(flag, "-a") == 0 && proto_pin_is_valid(value))
        {
            options->admin_pin = value;
        }
        else
        {
            return false;
        }
    }
    return true;
}

static void load_canvas(NetServer *ns, const char *canvas_file)
{
    switch (net_server_load_canvas(ns, canvas_file))
    {
    case CANVAS_LOADED:
        printf("loaded the canvas from %s\n", canvas_file);
        break;
    case CANVAS_FILE_MISSING:
        printf("no %s yet, starting with a blank canvas\n", canvas_file);
        break;
    case CANVAS_FILE_INVALID:
        printf("%s is damaged or a different size, starting with a blank canvas "
               "(the file will be replaced once someone places a pixel)\n",
               canvas_file);
        break;
    }
}

static void save_canvas(NetServer *ns, const char *canvas_file)
{
    if (!net_server_save_canvas(ns, canvas_file))
    {
        fprintf(stderr, "could not save the canvas to %s\n", canvas_file);
    }
}

int main(int argc, char **argv)
{
    ServerOptions options = {
        .cooldown_ms = GAME_DEFAULT_COOLDOWN_MS,
        .pixel_budget = GAME_DEFAULT_PIXEL_BUDGET,
        .canvas_file = DEFAULT_CANVAS_FILE,
    };

    if (!parse_args(argc, argv, &options))
    {
        fprintf(stderr,
                "usage: %s [-c cooldown_ms] [-p pixel_budget] [-f canvas_file] [-a admin_pin]\n"
                "admin_pin is %u to %u digits\n",
                argv[0], (unsigned)PROTO_PIN_MIN, (unsigned)PROTO_PIN_MAX);
        return 2;
    }
    const char *canvas_file = options.canvas_file;

    NetServer *ns = net_server_create((uint16_t)PROTO_DEFAULT_TCP_PORT, GAME_DEFAULT_WIDTH,
                                      GAME_DEFAULT_HEIGHT, options.cooldown_ms,
                                      options.pixel_budget);
    if (ns == NULL)
    {
        fprintf(stderr, "server failed to start\n");
        return 1;
    }

    if (options.admin_pin != NULL)
    {
        net_server_set_admin_pin(ns, options.admin_pin);
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    printf("canvas server: %ux%u canvas, %u pixel(s), one back every %u ms, TCP %u, "
           "discovery UDP %u\n",
           (unsigned)GAME_DEFAULT_WIDTH, (unsigned)GAME_DEFAULT_HEIGHT,
           (unsigned)options.pixel_budget, (unsigned)options.cooldown_ms,
           (unsigned)PROTO_DEFAULT_TCP_PORT, (unsigned)PROTO_DEFAULT_DISCOVERY_PORT);
    load_canvas(ns, canvas_file);
    printf(options.admin_pin != NULL
               ? "admin settings: on, open them with Ctrl+Shift+A in the client\n"
               : "admin settings: off, start with -a PIN to turn them on\n");
    printf("press Ctrl+C to stop\n");
    fflush(stdout);

    uint64_t next_save_ms = clock_now_ms() + SAVE_INTERVAL_MS;
    while (g_running && net_server_poll(ns, 1000))
    {
        if (clock_now_ms() >= next_save_ms)
        {
            save_canvas(ns, canvas_file);
            next_save_ms = clock_now_ms() + SAVE_INTERVAL_MS;
        }
    }

    printf("shutting down\n");
    save_canvas(ns, canvas_file);
    net_server_destroy(ns);
    return 0;
}
