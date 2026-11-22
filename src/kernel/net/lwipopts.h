#ifndef SODIUM_LWIPOPTS_H
#define SODIUM_LWIPOPTS_H

/* Sodium drives lwIP from the kernel's cooperative polling path. */
#define NO_SYS                         1
#define SYS_LIGHTWEIGHT_PROT           0
#define LWIP_TIMERS                    1
#define LWIP_IPV4                      1
#define LWIP_IPV6                      0
#define LWIP_ARP                       1
#define LWIP_ETHERNET                  1
#define LWIP_ICMP                      1
#define LWIP_RAW                       1
#define LWIP_TCP                       1
#define LWIP_TCP_KEEPALIVE              1
#define LWIP_UDP                       1
#define LWIP_DHCP                      1
#define LWIP_DNS                       1
#define LWIP_NETCONN                   0
#define LWIP_SOCKET                    0
#define LWIP_NETIF_STATUS_CALLBACK     1
#define LWIP_NETIF_LINK_CALLBACK       1
#define LWIP_CHECKSUM_CTRL_PER_NETIF   0
#define LWIP_CHECKSUM_ON_COPY          1
#define MEM_LIBC_MALLOC                0
#define MEMP_MEM_MALLOC                0
#define MEM_ALIGNMENT                  8
#define MEM_SIZE                       (128 * 1024)
#define MEMP_NUM_PBUF                  48
#define PBUF_POOL_SIZE                 24
#define PBUF_POOL_BUFSIZE              1600
#define MEMP_NUM_TCP_PCB               12
#define MEMP_NUM_TCP_PCB_LISTEN        4
#define MEMP_NUM_TCP_SEG               48
#define MEMP_NUM_SYS_TIMEOUT           16
#define TCP_MSS                        1460
#define TCP_WND                        (8 * TCP_MSS)
#define TCP_SND_BUF                    (8 * TCP_MSS)
#define TCP_SND_QUEUELEN               32
#define TCP_QUEUE_OOSEQ                0
#define LWIP_WND_SCALE                 0
#define LWIP_TCP_SACK_OUT              0
#define LWIP_STATS                     0
#define LWIP_PROVIDE_ERRNO             1
#define LWIP_NOASSERT                  1

#endif
