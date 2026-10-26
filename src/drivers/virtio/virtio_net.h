#ifndef VIRTIO_NET_H
#define VIRTIO_NET_H
#include "stdint.h"

void virtio_net_init(void);
int virtio_net_is_active(void);
int virtio_net_get_mac(uint8_t mac[6]);
int virtio_net_send(const void *frame, uint32_t length);
int virtio_net_receive(void *frame, uint32_t capacity);

#endif
