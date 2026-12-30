#include "user/bin/command.h"

void command_main(const char *path) {
    message_t reply;
    if (entry_request(MSG_FILE_UNLINK, path, NULL, &reply))
        tty_print("rm: failed.\n");
}
