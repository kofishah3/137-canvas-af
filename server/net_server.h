#ifndef NET_SERVER_H
#define NET_SERVER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct NetServer NetServer;

NetServer *net_server_create(uint16_t tcp_port, uint16_t width, uint16_t height,
                             uint32_t cooldown_ms);
void net_server_destroy(NetServer *ns);
bool net_server_poll(NetServer *ns, uint32_t timeout_ms);

#endif
