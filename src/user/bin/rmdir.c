#include "user/bin/command.h"

void command_main(const char *path) {
    message_t reply;
    if (entry_request(MSG_DIR_REMOVE, path, NULL, &reply))
        tty_print("rmdir: failed.\n");
}
