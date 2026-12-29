#ifndef STORAGE_CLIENT_H
#define STORAGE_CLIENT_H
#include "stdint.h"
int storage_send_file(int storage_pid, uint32_t dir_cluster, const char *filename,
                      const uint8_t *data, uint32_t size, int disk_idx);
/* Read exactly size bytes after a successful MSG_FILE_OPEN. */
int storage_read_data(int storage_pid, uint8_t *data, uint32_t size);
void *storage_read_file(int storage_pid, const char *path, uint32_t *size_out);
void *storage_read_file_at(int storage_pid, int disk, uint32_t dir, const char *path,
                           uint32_t *size_out);
int storage_spawn(int storage_pid, const char *path);
#endif
