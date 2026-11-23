#ifndef SODIUM_LWIP_CC_H
#define SODIUM_LWIP_CC_H

#include <stdint.h>
#include <stddef.h>

#define BYTE_ORDER LITTLE_ENDIAN
#define LWIP_PLATFORM_DIAG(x) do { } while (0)
#define LWIP_PLATFORM_ASSERT(message) do { \
    extern void kernel_panic(const char *); \
    kernel_panic(message); \
} while (0)
#define LWIP_RAND() lwip_port_random()
#define LWIP_NO_STDINT_H 0
#define LWIP_NO_INTTYPES_H 1
#define X8_F "02x"
#define U16_F "u"
#define S16_F "d"
#define X16_F "x"
#define U32_F "u"
#define S32_F "d"
#define X32_F "x"
#define SZT_F "u"
#define LWIP_NO_CTYPE_H 1

uint32_t lwip_port_random(void);

#endif
