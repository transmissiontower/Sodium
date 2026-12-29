#include "user/bin/command.h"

int storage_pid = -1;
uint32_t current_dir_cluster = 0;
int current_disk = 0;

void tty_print(const char *text) {
    if (text)
        (void)write(STDOUT_FILENO, text, strlen(text));
}

void tty_clear(void) {
    tty_print("\033[2J\033[H");
}

int resolve_target(const char *input, uint32_t *out_dir, char *out_name) {
    if (!input || !*input)
        return -1;
    char tmp[128];
    strncpy(tmp, input, 127);
    tmp[127] = 0;
    int len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/')
        tmp[--len] = 0;
    if (!tmp[0] || (tmp[0] == '/' && !tmp[1]))
        return -1;
    if (strstr(tmp, "/")) {
        if (qk_path_resolve_ext(current_dir_cluster, tmp, out_dir, out_name) != 0)
            return -1;
        if (out_name)
            out_name[15] = 0;
    } else {
        if (out_dir)
            *out_dir = current_dir_cluster;
        if (out_name) {
            strncpy(out_name, tmp, 15);
            out_name[15] = 0;
        }
    }
    return 0;
}

void *read_file(const char *filename, uint32_t *out_size) {
    if (storage_pid < 0)
        return 0;
    uint32_t dc = current_dir_cluster;
    char rn[64];
    message_t req, resp;
    memset(&req, 0, sizeof(req));
    req.type = MSG_FILE_OPEN;
    req.data3 = (uint32_t)current_disk;
    if (filename[0] == '/') {
        req.data1 = 0xFFFF;
        strncpy((char *)req.payload, filename, sizeof(req.payload) - 1);
    } else {
        if (strstr(filename, "/")) {
            if (qk_path_resolve_ext(current_dir_cluster, filename, &dc, rn) != 0)
                return 0;
            filename = rn;
        }
        req.data1 = dc;
        strncpy((char *)req.payload, filename, 12);
    }
    if (qk_ipc_send_recv(storage_pid, &req, &resp) != 0 || resp.type != MSG_FILE_SIZE)
        return 0;
    uint32_t size = resp.data1;
    if (!size)
        return 0;
    uint8_t *buf = malloc(size);
    if (!buf)
        return 0;
    if (storage_read_data(storage_pid, buf, size) != 0) {
        free(buf);
        return 0;
    }
    *out_size = size;
    return buf;
}

int save_file(const char *path, const char *data, uint32_t size) {
    uint32_t dc = current_dir_cluster;
    char en[64];
    if (resolve_target(path, &dc, en) != 0)
        return -1;
    return storage_send_file(storage_pid, dc, en, (const uint8_t *)data, size, 0);
}

int read_line_blocking(char *out, int max_len) {
    if (!out || max_len < 1) return -1;
    int ptr = 0;
    while (ptr < max_len - 1) {
        char c;
        int n = read(STDIN_FILENO, &c, 1);
        if (n < 0 || (!n && !ptr)) return -1;
        if (!n) break;
        if (c == '\n') break;
        out[ptr++] = c;
    }
    out[ptr] = 0;
    return 0;
}

int main(int argc, char **argv, char **envp) {
    (void)argc;
    (void)argv;
    (void)envp;
    int shell_pid = qk_get_server_pid(QK_SERVER_TTYSH);
    if (shell_pid <= 0)
        return 1;
    storage_pid = qk_get_server_pid(QK_SERVER_STORAGE);
    qk_set_proc_name(-1, "command");
    message_t start;
    do {
        if (qk_ipc_recv(&start) != 0)
            return 1;
    } while (start.sender_pid != shell_pid || start.type != MSG_CLI_START);
    start.payload[sizeof(start.payload) - 1] = 0;
    current_dir_cluster = start.data1;
    current_disk = (int)start.data2;
    command_main((const char *)start.payload);
    return 0;
}
