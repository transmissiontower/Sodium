#include "user/bin/command.h"
#include "user/clients/net_client.h"

static void print_ipv4(const uint8_t ip[4]) {
    char n[4];
    for (int i = 0; i < 4; ++i) {
        int_to_str(ip[i], n, 0);
        tty_print(n);
        if (i != 3) tty_print(".");
    }
}

void command_main(const char *args) {
    (void)args;
    qk_net_config_t config;
    if (qk_net_configure(&config) != 0) {
        tty_print("net: DHCP configuration failed; check the NIC and DHCP server\n");
        return;
    }
    tty_print("VirtIO network: up\nMAC: ");
    for (int i = 0; i < 6; ++i) {
        char h[9];
        uint_to_hex(config.mac[i], h);
        tty_print(h + 6);
        if (i != 5) tty_print(":");
    }
    tty_print("\nIPv4: ");
    print_ipv4(config.address);
    tty_print("\nNetmask: ");
    print_ipv4(config.netmask);
    tty_print("\nGateway: ");
    print_ipv4(config.gateway);
    tty_print("\nDNS: ");
    print_ipv4(config.dns);
    tty_print("\nLease: ");
    char lease[16];
    int_to_str((int)config.lease_seconds, lease, 0);
    tty_print(lease);
    tty_print(" s\n");
    qk_net_raw_release();
}
