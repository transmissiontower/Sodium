#include "user/bin/command.h"

int storage_pid = -1;
uint32_t current_dir_cluster = 0;
int current_disk = 0;
const char *current_path;
static const char *arguments;
static const uint8_t *quoted;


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
    char tmp[QK_PATH_SIZE];
    size_t len = strlen(input);
    if (len >= sizeof(tmp))
        return -1;
    memcpy(tmp, input, len + 1);
    while (len > 1 && tmp[len - 1] == '/')
        tmp[--len] = 0;
    if (!strcmp(tmp, "/") ||
        qk_path_resolve_ext(current_disk, current_dir_cluster, tmp, out_dir, out_name))
        return -1;
    return 0;
}

void *read_file(const char *filename, uint32_t *out_size) {
    uint32_t dir = current_dir_cluster;
    char name[QK_NAME_SIZE];
    if (filename[0] == '/') {
        dir = 0xFFFFu;
    } else if (strchr(filename, '/')) {
        if (qk_path_resolve_ext(current_disk, current_dir_cluster, filename, &dir, name) != 0)
            return 0;
        filename = name;
    }
    return storage_read_file_at(storage_pid, current_disk, dir, filename, out_size);
}

int save_file(const char *path, const char *data, uint32_t size) {
    uint32_t dc = current_dir_cluster;
    char en[QK_NAME_SIZE];
    if (resolve_target(path, &dc, en) != 0)
        return -1;
    return storage_send_file(storage_pid, dc, en, (const uint8_t *)data, size, current_disk);
}

bool argument_separator(const char *p) {
    if (*p != ' ' && *p != '\t')
        return false;
    size_t pos = p - arguments;
    return !quoted || !(quoted[pos / 8] & (1u << (pos % 8)));
}

int split_pair(const char *args, char *first, size_t capacity, const char **second) {
    while (argument_separator(args))
        args++;
    const char *sep = args;
    while (*sep && !argument_separator(sep))
        sep++;
    if (!*sep || sep == args || (size_t)(sep - args) >= capacity)
        return -1;
    memcpy(first, args, sep - args);
    first[sep - args] = 0;
    while (argument_separator(sep))
        sep++;
    *second = sep;
    return *sep ? 0 : -1;
}

int entry_request(int type, const char *path, const char *other, message_t *reply) {
    message_t req = {.type = type, .data2 = current_dir_cluster, .data3 = (uint32_t)current_disk};
    char *name = (char *)req.payload;
    if (!*path || (type != MSG_DIR_REMOVE && path[strlen(path) - 1] == '/') ||
        resolve_target(path, &req.data1, name))
        return -1;
    size_t offset = strlen(name) + 1;
    if (type == MSG_FILE_RENAME) {
        // A trailing slash requires an existing directory, including "/".
        char directory[QK_PATH_SIZE];
        size_t len = strlen(other);
        if (len && other[len - 1] == '/') {
            if (len + 2 > sizeof(directory))
                return -1;
            memcpy(directory, other, len);
            strcpy(directory + len, ".");
            other = directory;
        }
        if (resolve_target(other, &req.data2, name + offset))
            return -1;
    } else if (other) {
        if (strlen(other) >= sizeof(req.payload) - offset)
            return -1;
        strcpy(name + offset, other);
    }
    return !qk_ipc_send_recv(storage_pid, &req, reply) && reply->type == MSG_OK ? 0 : -1;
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
    arguments = (const char *)start.payload;
    if (start.data3 && start.data3 < sizeof(start.payload) && start.data3 == strlen(arguments) + 1) {
        current_path = arguments + start.data3;
        size_t mask = start.data3 + strlen(current_path) + 1;
        if (mask + (strlen(arguments) + 7) / 8 <= sizeof(start.payload))
            quoted = start.payload + mask;
    }
    command_main(arguments);
    return 0;
}
