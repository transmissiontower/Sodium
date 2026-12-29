#ifndef SODIUM_FORMAT_H
#define SODIUM_FORMAT_H

#include <stdint.h>

int int_to_str(int x, char str[], int d);
void time_to_str(int x, char *buf);
void uint_to_hex(uint32_t val, char *buf);

#endif
