#ifndef SODIUM_LWIP_PORT_H
#define SODIUM_LWIP_PORT_H

#include "abi/net.h"

int lwip_port_init(void);
int lwip_port_activate(void);
int lwip_port_configure(qk_net_config_t *config);
int lwip_port_ping(const uint8_t address[4], uint16_t sequence, qk_ping_reply_t *reply);
int lwip_port_ensure_configured(uint32_t timeout_ms);
void lwip_port_poll(void);
void lwip_port_release_owner(int pid);
int lwip_port_is_active(void);
int lwip_port_resolve(const char *hostname, uint8_t address[4]);
int lwip_port_set_dns(const uint8_t servers[][4], uint32_t count);

#endif
