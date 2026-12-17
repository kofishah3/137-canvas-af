#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/protocol.h"
#include "game.h"
#include "net_server.h"

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

int main(int argc, char **argv)
{
    uint32_t cooldown_ms = GAME_DEFAULT_COOLDOWN_MS;
    char *end = NULL;

    if (argc == 3 && strcmp(argv[1], "-c") == 0)
    {
        cooldown_ms = (uint32_t)strtoul(argv[2], &end, 10);
    }
    if ((argc != 1 && argc != 3) || (argc == 3 && (end == argv[2] || *end != '\0')))
    {
        fprintf(stderr, "usage: %s [-c cooldown_ms]\n", argv[0]);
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
    printf("press Ctrl+C to stop\n");
    fflush(stdout);

    while (g_running && net_server_poll(ns, 1000))
    {
    }

    printf("shutting down\n");
    net_server_destroy(ns);
    return 0;
}
