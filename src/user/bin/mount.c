#include "user/bin/command.h"

void command_main(const char *args) {
    int ndisks = qk_disk_count();
    if (!args || !*args) {
        for (int i = 0; i < ndisks; i++) {
            disk_info_t info;
            if (qk_disk_info(i, &info) != 0)
                continue;
            uint32_t mb = info.capacity_lo / 2048;
            char line[80];
            snprintf(line, sizeof(line), "  sd%d %s %u %s\n",
                     i, info.read_only ? "Read-only" : "Disk", mb >= 1024 ? mb / 1024 : mb,
                     mb >= 1024 ? "GB" : "MB");
            tty_print(line);
        }
        return;
    }

    int idx = -1;
    if (args[0] == 's' && args[1] == 'd' && args[2] >= '0' && args[2] <= '9')
        idx = args[2] - '0';
    else if (args[0] >= '0' && args[0] <= '9')
        idx = args[0] - '0';
    if (idx < 0 || idx >= ndisks) {
        tty_print("  mnt: invalid. use sd0..sd9\n");
        return;
    }
    message_t m, r;
    memset(&m, 0, sizeof(m));
    m.type = MSG_DISK_MOUNT;
    m.data1 = (uint32_t)idx;
    qk_ipc_send_recv(storage_pid, &m, &r);
    if (r.type == MSG_OK) {
        tty_print("  sd");
        char c[2] = {'0' + idx, 0};
        tty_print(c);
        tty_print(" mounted\n");
    } else {
        tty_print("  mnt: failed.\n");
    }
}
