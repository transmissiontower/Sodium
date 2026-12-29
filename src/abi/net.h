#ifndef SODIUM_ABI_NET_H
#define SODIUM_ABI_NET_H

#include "stdint.h"

typedef struct {
    uint8_t mac[6];
    uint8_t address[4];
    uint8_t netmask[4];
    uint8_t gateway[4];
    uint8_t dns[4];
    uint32_t lease_seconds;
} qk_net_config_t;

typedef struct {
    uint32_t elapsed_us;
    uint32_t ttl;
} qk_ping_reply_t;

#endif
