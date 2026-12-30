#include "user/bin/command.h"

void command_main(const char *args) {
    bool symbolic = !strncmp(args, "-s", 2) && argument_separator(args + 2);
    char target[QK_PATH_SIZE];
    const char *path;
    if (symbolic)
        args += 3;
    if (split_pair(args, target, sizeof(target), &path)) {
        tty_print("usage: ln [-s] <target> <link>\n");
        return;
    }
    message_t reply;
    if (entry_request(symbolic ? MSG_FILE_SYMLINK : MSG_FILE_LINK, path, target, &reply))
        tty_print("ln: failed.\n");
}
