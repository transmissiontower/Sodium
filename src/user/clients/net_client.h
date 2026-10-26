#ifndef SODIUM_NET_CLIENT_H
#define SODIUM_NET_CLIENT_H

#include "stdint.h"

typedef struct {
    uint8_t mac[6];
    uint8_t address[4];
    uint8_t netmask[4];
    uint8_t gateway[4];
    uint8_t dns[4];
    uint32_t lease_seconds;
} qk_net_config_t;

int qk_net_configure(qk_net_config_t *config);

#endif
