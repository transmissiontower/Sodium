#include "user/clients/storage_client.h"
#include <stdlib.h>
#include <string.h>
#include "user/runtime/libapi.h"

// Each directory reply contains complete "directory|id|name\n" records.
bool storage_next_entry(const message_t *reply, size_t *offset, storage_entry_t *out) {
    const uint8_t *data = reply->payload;
    size_t i = *offset, size = sizeof(reply->payload);
    if (i > size - 4 || (data[i] != '0' && data[i] != '1') || data[i + 1] != '|')
        return false;
    out->is_dir = data[i] == '1';
    i += 2;
    uint32_t id = 0;
    if (data[i] < '0' || data[i] > '9')
        return false;
    while (i < size && data[i] >= '0' && data[i] <= '9') {
        unsigned digit = data[i++] - '0';
        if (id > (UINT32_MAX - digit) / 10)
            return false;
        id = id * 10 + digit;
    }
    if (i == size || data[i++] != '|')
        return false;
    size_t start = i;
    while (i < size && data[i] && data[i] != '\n')
        i++;
    if (i == size || data[i] != '\n' || i == start || i - start >= sizeof(out->name))
        return false;
    out->cluster = id;
    memcpy(out->name, data + start, i - start);
    out->name[i - start] = 0;
    *offset = i + 1;
    return true;
}

int storage_read_data(int storage_pid, uint8_t *data, uint32_t size) {
    uint32_t offset = 0;
    while (offset < size) {
        message_t req = {.type = MSG_REQ_DATA, .data1 = offset, .data2 = sizeof(req.payload)};
        message_t resp;
        if (qk_ipc_send_recv(storage_pid, &req, &resp) != 0 || resp.type != MSG_FILE_DATA ||
            !resp.data1 || resp.data1 > sizeof(resp.payload) || resp.data1 > size - offset)
            return -1;
        memcpy(data + offset, resp.payload, resp.data1);
        offset += resp.data1;
    }
    return 0;
}

void *storage_read_file_at(int storage_pid, int disk, uint32_t dir, const char *path,
                           uint32_t *size_out) {
    if (size_out)
        *size_out = 0;
    if (storage_pid < 0 || !path)
        return 0;
    message_t req, resp;
    memset(&req, 0, sizeof(req));
    req.type = MSG_FILE_OPEN;
    req.data1 = dir;
    req.data3 = (uint32_t)disk;
    if (strlen(path) >= sizeof(req.payload))
        return NULL;
    strcpy((char *)req.payload, path);
    if (qk_ipc_send_recv(storage_pid, &req, &resp) != 0 || resp.type != MSG_FILE_SIZE ||
        resp.data1 == UINT32_MAX)
        return 0;
    uint32_t size = resp.data1;
    uint8_t *data = (uint8_t *)malloc(size + 1);
    if (!data) {
        req = (message_t){.type = MSG_REQ_DATA};
        qk_ipc_send_recv(storage_pid, &req, &resp);
        return 0;
    }
    if (storage_read_data(storage_pid, data, size) != 0) {
        free(data);
        return 0;
    }
    data[size] = 0;
    if (size_out)
        *size_out = size;
    return data;
}

void *storage_read_file(int storage_pid, const char *path, uint32_t *size_out) {
    return storage_read_file_at(storage_pid, 0, 0xFFFFu, path, size_out);
}

int storage_spawn(int storage_pid, const char *path) {
    uint32_t size;
    void *image = storage_read_file(storage_pid, path, &size);
    if (!image)
        return -1;
    int pid = qk_spawn(image, size);
    free(image);
    return pid;
}

static int wait_for_storage_reply(int storage_pid, message_t *out) {
    message_t resp;
    while (1) {
        qk_ipc_recv(&resp);
        if (resp.sender_pid == storage_pid) {
            if (out)
                *out = resp;
            return resp.type;
        }
    }
}
int storage_send_file(int storage_pid, uint32_t dir_cluster, const char *filename,
                      const uint8_t *data, uint32_t size, int disk_idx) {
    if (storage_pid < 0 || !filename || strlen(filename) >= QK_NAME_SIZE)
        return -1;
    if (size > 0 && !data)
        return -1;
    message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MSG_FILE_SAVE_BEGIN;
    msg.data1 = dir_cluster;
    msg.data2 = size;
    msg.data3 = (uint32_t)disk_idx;
    strcpy((char *)msg.payload, filename);
    qk_sys_ipc_send(storage_pid, &msg);
    if (wait_for_storage_reply(storage_pid, 0) != MSG_OK)
        return -1;
    uint32_t sent = 0;
    while (sent < size) {
        uint32_t chunk = size - sent;
        if (chunk > sizeof(msg.payload))
            chunk = sizeof(msg.payload);
        memset(&msg, 0, sizeof(msg));
        msg.type = MSG_FILE_SAVE_CHUNK;
        msg.data1 = chunk;
        memcpy(msg.payload, data + sent, chunk);
        qk_sys_ipc_send(storage_pid, &msg);
        if (wait_for_storage_reply(storage_pid, 0) != MSG_OK)
            return -1;
        sent += chunk;
    }
    memset(&msg, 0, sizeof(msg));
    msg.type = MSG_FILE_SAVE_END;
    msg.data1 = size;
    qk_sys_ipc_send(storage_pid, &msg);
    return (wait_for_storage_reply(storage_pid, 0) == MSG_OK) ? 0 : -1;
}
