#ifndef SODIUM_NETDB_H
#define SODIUM_NETDB_H
#include "sys/socket.h"

struct hostent {
    char *h_name;
    char **h_aliases;
    int h_addrtype;
    int h_length;
    char **h_addr_list;
};

struct addrinfo {
    int ai_flags;
    int ai_family;
    int ai_socktype;
    int ai_protocol;
    socklen_t ai_addrlen;
    char *ai_canonname;
    struct sockaddr *ai_addr;
    struct addrinfo *ai_next;
};

#define AI_PASSIVE      0x0001
#define AI_CANONNAME    0x0002
#define AI_NUMERICHOST  0x0004
#define AI_NUMERICSERV  0x0400
#define EAI_AGAIN       -3
#define EAI_BADFLAGS    -1
#define EAI_FAIL        -4
#define EAI_FAMILY      -6
#define EAI_MEMORY      -10
#define EAI_NONAME      -2
#define EAI_SERVICE     -8
#define EAI_SOCKTYPE    -7

int getaddrinfo(const char *node, const char *service,
                const struct addrinfo *hints, struct addrinfo **result);
void freeaddrinfo(struct addrinfo *result);
const char *gai_strerror(int error);
struct hostent *gethostbyname(const char *name);

#endif
