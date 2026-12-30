#include "user/bin/command.h"

void command_main(const char *path) {
    message_t reply;
    if (entry_request(MSG_FILE_READLINK, path, NULL, &reply)) {
        tty_print("readlink: failed.\n");
        return;
    }
    for (size_t i = 0; i < sizeof(reply.payload) && reply.payload[i]; ++i)
        if (reply.payload[i] < 32 || reply.payload[i] == 127)
            reply.payload[i] = '?';
    reply.payload[sizeof(reply.payload) - 1] = 0;
    tty_print((char *)reply.payload);
    tty_print("\n");
}
