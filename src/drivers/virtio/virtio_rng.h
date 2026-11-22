#ifndef SODIUM_VIRTIO_RNG_H
#define SODIUM_VIRTIO_RNG_H
#include "stdint.h"

int virtio_rng_init(void);
int virtio_rng_is_ready(void);
int virtio_rng_read(void *buffer, uint32_t length);

#endif
