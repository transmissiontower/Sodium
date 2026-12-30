#include "user/bin/command.h"

void command_main(const char *args) {
    char source[QK_PATH_SIZE];
    const char *destination;
    if (split_pair(args, source, sizeof(source), &destination)) {
        tty_print("usage: mv <source> <destination>\n");
        return;
    }
    message_t reply;
    if (entry_request(MSG_FILE_RENAME, source, destination, &reply))
        tty_print("mv: failed.\n");
}
