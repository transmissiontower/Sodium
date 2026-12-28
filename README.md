# Networking

The QEMU run targets attach VirtIO network and random-number devices. `net status` and `ping <host>` obtain IPv4 settings through DHCP. Sodium includes a kernel-owned lwIP IPv4/TCP stack and a bounded IPv4 stream-socket API for plain TCP/HTTP. HTTPS/TLS and several POSIX socket features are not available yet. The raw-frame compatibility calls are single-owner and stop receiving packets once the stack activates.

Rebuild existing networking programs for the updated system call numbers. To include curl, run `make curl CURL_SOURCE_DIR=/path/to/curl` with the revision pinned in `scripts/build-curl-sodium.sh`, then run `make image`.
