#ifndef UFT_NET_H
#define UFT_NET_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

int net_udp_socket(void);
int net_bind(int fd, uint16_t port);          /* port 0 = kernel picks one */
int net_local_port(int fd, uint16_t *out);
int net_resolve(const char *ipv4, uint16_t port, struct sockaddr_in *out);
int net_set_rcv_timeout(int fd, unsigned ms);

/* Reads UFT_DROP_RATE and UFT_CORRUPT_RATE. Call once at startup. */
void net_init_failure_injection(void);

ssize_t net_send(int fd, const struct sockaddr_in *to,
                 const uint8_t *buf, size_t len);

/* Returns bytes read, 0 on timeout, -1 on error. Our protocol has no
 * zero-length datagrams, so 0 is unambiguous. */
ssize_t net_recv(int fd, struct sockaddr_in *from, uint8_t *buf, size_t cap);

/* Like net_recv, but returns -1 with errno == EINTR when a signal arrives
 * instead of retrying, so a caller with a shutdown flag can act on it. */
ssize_t net_recv_intr(int fd, struct sockaddr_in *from, uint8_t *buf, size_t cap);

bool net_same_peer(const struct sockaddr_in *a, const struct sockaddr_in *b);
const char *net_addr_str(const struct sockaddr_in *a, char *buf, size_t cap);

int parse_port(const char *s, uint16_t *out);


#endif /* UFT_NET_H */
