#include "user/bin/command.h"

void command_main(const char *args) {
    (void)args;
    uint8_t mac[6];
    int status = qk_net_status(mac);
    if (status == -2) {
        tty_print("net: VirtIO device found, but initialization failed; see boot log\n");
        return;
    }
    if (status != 0) {
        tty_print("net: no VirtIO network device found; enable virtio-net in the emulator\n");
        return;
    }
    tty_print("VirtIO network: up\nMAC: ");
    for (int i = 0; i < 6; ++i) {
        char h[9];
        uint_to_hex(mac[i], h);
        tty_print(h + 6);
        if (i != 5) tty_print(":");
    }
    tty_print("\nIPv4: 10.0.2.15 (QEMU user network)\nGateway: 10.0.2.2\n");
}
