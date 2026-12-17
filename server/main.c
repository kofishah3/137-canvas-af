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

static bool parse_args(int argc, char **argv, uint32_t *cooldown_ms, const char **canvas_file)
{
    for (int i = 1; i < argc; i += 2)
    {
        if (i + 1 >= argc)
        {
            return false;
        }
        const char *flag = argv[i];
        const char *value = argv[i + 1];

        if (strcmp(flag, "-c") == 0)
        {
            char *end = NULL;
            unsigned long ms = strtoul(value, &end, 10);
            if (end == value || *end != '\0')
            {
                return false;
            }
            *cooldown_ms = (uint32_t)ms;
        }
        else if (strcmp(flag, "-f") == 0)
        {
            *canvas_file = value;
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
    uint32_t cooldown_ms = GAME_DEFAULT_COOLDOWN_MS;
    const char *canvas_file = DEFAULT_CANVAS_FILE;

    if (!parse_args(argc, argv, &cooldown_ms, &canvas_file))
    {
        fprintf(stderr, "usage: %s [-c cooldown_ms] [-f canvas_file]\n", argv[0]);
        return 2;
    }

    NetServer *ns = net_server_create((uint16_t)PROTO_DEFAULT_TCP_PORT, GAME_DEFAULT_WIDTH,
                                      GAME_DEFAULT_HEIGHT, cooldown_ms);
    if (ns == NULL)
    {
        fprintf(stderr, "server failed to start\n");
        return 1;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    printf("canvas server: %ux%u canvas, %u ms cooldown, TCP %u, discovery UDP %u\n",
           (unsigned)GAME_DEFAULT_WIDTH, (unsigned)GAME_DEFAULT_HEIGHT, (unsigned)cooldown_ms,
           (unsigned)PROTO_DEFAULT_TCP_PORT, (unsigned)PROTO_DEFAULT_DISCOVERY_PORT);
    load_canvas(ns, canvas_file);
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
