
<<<<<<< HEAD
=======
The QEMU run targets attach VirtIO network and random-number devices. `net status` and `ping <host>` obtain IPv4 settings through DHCP. Sodium includes a kernel-owned lwIP IPv4/TCP stack and a bounded IPv4 stream-socket API for plain TCP/HTTP. HTTPS/TLS and several POSIX socket features are not available yet. The raw-frame compatibility calls are single-owner and stop receiving packets once the stack activates. See [the networking notes](docs/networking.md) for configuration and current limits.
>>>>>>> d832eb4 (feat: add TCP/IP sockets and curl port)
