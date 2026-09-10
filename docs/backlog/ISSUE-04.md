<!-- labels: area:common,type:feature -->
<!-- milestone: M0 — Foundation -->
<!-- depends: 01, 03 -->
# Socket helpers, timeouts and failure injection

## Goal

Wrap the Berkeley socket calls once, so the retransmission logic in the sender
and receiver reads like the algorithm and not like errno handling. This module
is also the single choke point where packet loss and corruption are injected
for testing (PROTOCOL.md §10).

## Scope

`src/common/net.h`:

```c
int  net_udp_socket(void);                              /* SOCK_DGRAM, errno on failure */
int  net_bind(int fd, uint16_t port);                   /* port 0 = ephemeral */
int  net_local_port(int fd, uint16_t *port_out);        /* getsockname */
int  net_resolve(const char *host, uint16_t port, struct sockaddr_in *out);
int  net_set_rcv_timeout(int fd, unsigned ms);          /* SO_RCVTIMEO */

ssize_t net_send(int fd, const struct sockaddr_in *to,
                 const uint8_t *buf, size_t len);
/* Returns bytes, 0 on timeout, -1 on error. Fills `from`. */
ssize_t net_recv(int fd, struct sockaddr_in *from, uint8_t *buf, size_t cap);

bool net_same_peer(const struct sockaddr_in *a, const struct sockaddr_in *b);
```

Failure injection, read once at startup from the environment:

- `UFT_DROP_RATE` — probability in `[0,1]` that `net_send` returns success
  without actually calling `sendto`.
- `UFT_CORRUPT_RATE` — probability that one random bit of the datagram is
  flipped before `sendto`.
- Seed `srand()` from `getpid() ^ time(NULL)` so concurrent processes do not
  drop the same packets.
- Both must log at debug level when they fire, so a demo can point at the line.

`net_resolve` takes a dotted-quad address; `inet_pton` is enough, no DNS
needed for a LAN assignment. IPv4 only — say so explicitly in the README rather
than half-supporting IPv6.

## Acceptance criteria

- [ ] `net_recv` returns `0` (not `-1`) on `EAGAIN`/`EWOULDBLOCK`, so callers
      distinguish timeout from error without touching `errno`.
- [ ] Every wrapper retries on `EINTR` instead of failing.
- [ ] With `UFT_DROP_RATE=1.0` no datagram reaches the wire (verify with a
      loopback listener or `tcpdump -i lo`).
- [ ] With `UFT_CORRUPT_RATE=1.0` every datagram fails `uft_unpack` on receipt.
- [ ] `net_local_port` on a socket bound to port 0 returns the kernel-assigned
      port.

## Notes

`SO_RCVTIMEO` takes a `struct timeval`; a zero timeval means *no timeout*, not
"return immediately" — an easy way to hang the sender forever. Guard against
`ms == 0`.

Do not set `SO_REUSEADDR` on the control socket. For UDP it would let a second
receiver bind port 9000 and silently steal half the handshakes.
