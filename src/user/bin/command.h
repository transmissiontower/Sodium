#ifndef SODIUM_COMMAND_H
#define SODIUM_COMMAND_H

#include "abi/ipc.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "user/runtime/libapi.h"
#include "user/runtime/path.h"
#include "user/clients/storage_client.h"
#include <stddef.h>
#include <unistd.h>

#define C_RESET "\033[0m"
#define C_DIM "\033[2m"
#define C_RED "\033[31m"
#define C_GREEN "\033[32m"
#define C_YELLOW "\033[33m"
#define C_CYAN "\033[36m"
#define C_BCYAN "\033[96m"
#define NANO_BUFFER_SIZE 4096

extern int storage_pid;
extern uint32_t current_dir_cluster;
extern int current_disk;
extern const char *current_path;

void tty_print(const char *text);
void tty_clear(void);
int resolve_target(const char *input, uint32_t *out_dir, char *out_name);
void *read_file(const char *filename, uint32_t *out_size);
int save_file(const char *path, const char *data, uint32_t size);
int entry_request(int type, const char *path, const char *other, message_t *reply);
bool argument_separator(const char *p);
int split_pair(const char *args, char *first, size_t capacity, const char **second);
int read_line_blocking(char *out, int max_len);

void command_main(const char *args);

#endif
