#ifndef SODIUM_NET_RAW_H
#define SODIUM_NET_RAW_H
int net_raw_claim(void);
void net_raw_release(void);
void net_raw_release_owner(int pid);
void net_raw_revoke(void);
#endif
