#include "user/bin/command.h"

void command_main(const char *path) {
    if (!*path) {
        tty_print("touch: need a name.\n");
        return;
    }
    uint32_t dc = current_dir_cluster;
    char en[QK_NAME_SIZE];
    if (resolve_target(path, &dc, en) != 0) {
        tty_print("touch: bad path.\n");
        return;
    }
    message_t msg = {.type = MSG_FILE_TOUCH, .data1 = dc, .data3 = (uint32_t)current_disk};
    message_t reply;
    strcpy((char *)msg.payload, en);
    if (!qk_ipc_send_recv(storage_pid, &msg, &reply) && reply.type == MSG_OK)
        tty_print("touch: done.\n");
    else
        tty_print("touch: failed.\n");
}
