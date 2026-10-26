# Networking

The QEMU run targets attach a VirtIO network device to QEMU user-mode networking. `net status` and `ping <host>` obtain IPv4 address, gateway, and DNS settings through DHCP. Ping continues until Ctrl+C. TCP and sockets are not implemented yet.
