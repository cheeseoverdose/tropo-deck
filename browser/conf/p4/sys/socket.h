// What NetSurf's urldb.c asks of a network's headers, to tell an address in figures from a name. There is no network here
#ifndef CONF_SOCKET_H
#define CONF_SOCKET_H
#include <stdint.h>
#include <sys/types.h>
#define AF_INET 2
#define AF_INET6 10
struct in_addr { uint32_t s_addr; };
struct in6_addr { uint8_t s6_addr[16]; };
static inline int socket(int domain, int type, int protocol) { (void)domain; (void)type; (void)protocol; return -1; }
int inet_aton(const char *cp, struct in_addr *inp);
int inet_pton(int af, const char *src, void *dst);
#endif
