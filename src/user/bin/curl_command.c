#include "command.h"
#include "string.h"

extern int curl_cli_main(int argc, char **argv);

void command_main(const char *args) {
    char storage[4096];
    char *argv[64];
    int argc = 1;
    size_t length = args ? strlen(args) : 0;
    if (length >= sizeof(storage)) {
        tty_print("curl: arguments too long\n");
        return;
    }
    memcpy(storage, args ? args : "", length + 1);
    argv[0] = "curl";
    char *p = storage;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (argc >= (int)(sizeof(argv) / sizeof(argv[0])) - 1) {
            tty_print("curl: too many arguments\n");
            return;
        }
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') ++p;
        if (*p) *p++ = 0;
    }
    argv[argc] = 0;
    curl_cli_main(argc, argv);
}
