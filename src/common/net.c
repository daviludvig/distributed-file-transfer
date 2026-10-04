#include "common/net.h"
#include "common/log.h"
#include "common/protocol.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static double g_drop_rate    = 0.0;
static double g_corrupt_rate = 0.0;

/*
 * Initializes the network failure injection system.
 * Reads the drop and corrupt rates from environment variables.
 * @return 0 on success, -1 on failure.
 */
void net_init_failure_injection(void)
{
    const char *d = getenv("UFT_DROP_RATE");
    const char *c = getenv("UFT_CORRUPT_RATE");
    if (d != NULL) g_drop_rate    = atof(d);
    if (c != NULL) g_corrupt_rate = atof(c);

    /* Mix in the pid so concurrent processes do not drop the same packets. */
    srand((unsigned)getpid() ^ (unsigned)time(NULL));

    if (g_drop_rate > 0.0 || g_corrupt_rate > 0.0)
        LOG_WARN("failure injection active: drop=%.2f corrupt=%.2f",
                 g_drop_rate, g_corrupt_rate);
}

static bool roll(double p)
{
    return p > 0.0 && (double)rand() / (double)RAND_MAX < p;
}

/* Creates a UDP socket and returns its file descriptor.
 * Returns -1 on error with errno set.
*/
int net_udp_socket(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) LOG_ERROR("socket: %s", strerror(errno));
    return fd;
}

int net_bind(int fd, uint16_t port)
{
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        LOG_ERROR("bind port %u: %s", port, strerror(errno));
        return -1;
    }
    return 0;
}

int net_local_port(int fd, uint16_t *out)
{
    struct sockaddr_in addr;
    socklen_t len = sizeof addr;

    if (getsockname(fd, (struct sockaddr *)&addr, &len) != 0) {
        LOG_ERROR("getsockname: %s", strerror(errno));
        return -1;
    }
    *out = ntohs(addr.sin_port);
    return 0;
}

/**
 * Resolves an IPv4 address and port to a sockaddr_in structure.
 * @param ipv4 The IPv4 address to resolve.
 * @param port The port to resolve.
 * @param out A pointer to the sockaddr_in structure to fill.
 * @return 0 on success, -1 on failure.
 */
int net_resolve(const char *ipv4, uint16_t port, struct sockaddr_in *out)
{
    memset(out, 0, sizeof *out);
    out->sin_family = AF_INET;
    out->sin_port   = htons(port);

    /* IPv4 only, no DNS: the assignment is scoped to a LAN. */
    if (inet_pton(AF_INET, ipv4, &out->sin_addr) != 1) {
        LOG_ERROR("invalid IPv4 address: %s", ipv4);
        return -1;
    }
    return 0;
}

// Sets the receive timeout for a UDP socket.
int net_set_rcv_timeout(int fd, unsigned ms)
{
    /* A zero timeval means "block forever", not "return immediately". */
    if (ms == 0) ms = 1;

    struct timeval tv = {
        .tv_sec  = ms / 1000,
        .tv_usec = (ms % 1000) * 1000
    };

    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0) {
        LOG_ERROR("SO_RCVTIMEO: %s", strerror(errno));
        return -1;
    }
    return 0;
}

ssize_t net_send(int fd, const struct sockaddr_in *to,
                 const uint8_t *buf, size_t len)
{
    if (roll(g_drop_rate)) {
        LOG_DEBUG("injected drop of %zu bytes", len);
        return (ssize_t)len;   /* lie to the caller: the packet "went out" */
    }

    const uint8_t *out = buf;
    uint8_t copy[UFT_MAX_DATAGRAM];

    if (roll(g_corrupt_rate) && len > 0 && len <= sizeof copy) {
        memcpy(copy, buf, len);
        size_t byte = (size_t)rand() % len;
        copy[byte] ^= (uint8_t)(1u << (rand() % 8));
        LOG_DEBUG("injected bit flip at byte %zu", byte);
        out = copy;
    }

    for (;;) {
        ssize_t n = sendto(fd, out, len, 0,
                           (const struct sockaddr *)to, sizeof *to);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) LOG_ERROR("sendto: %s", strerror(errno));
        return n;
    }
}


/*
 * Shared body of the two public receive wrappers.
 * If `retry_on_intr` is true, then a signal-interrupted read will be retried.
 * If `retry_on_intr` is false, then a signal-interrupted read will return -1
 * with errno set to EINTR.
 *
 * The decision to retry or not is a policy decision that belongs to the caller,
 * not to the socket layer.
 *
 * Returns bytes read, 0 on timeout, -1 on error with errno preserved.
 */
static ssize_t recv_impl(int fd, struct sockaddr_in *from, uint8_t *buf,
                         size_t cap, bool retry_on_intr)
{
    for (;;) {
        socklen_t alen = sizeof *from;
        ssize_t n = recvfrom(fd, buf, cap, 0,
                             (struct sockaddr *)from, &alen);
        if (n < 0) {
            if (errno == EINTR && retry_on_intr) continue;
            if (errno == EINTR) return -1;  /* errno says EINTR for the caller */
            if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
            LOG_ERROR("recvfrom: %s", strerror(errno));
            return -1;
        }
        return n;
    }
}

/* Retries on EINTR. Use this unless you have a signal handler to act on. */
ssize_t net_recv(int fd, struct sockaddr_in *from, uint8_t *buf, size_t cap)
{
    return recv_impl(fd, from, buf, cap, true);
}

/* Returns -1 with errno == EINTR instead of retrying, so a caller with a
 * shutdown flag gets a chance to check it. */
ssize_t net_recv_intr(int fd, struct sockaddr_in *from, uint8_t *buf, size_t cap)
{
    return recv_impl(fd, from, buf, cap, false);
}

// Checks if two sockaddr_in structures represent the same peer (IP address and port).
bool net_same_peer(const struct sockaddr_in *a, const struct sockaddr_in *b)
{
    return a->sin_addr.s_addr == b->sin_addr.s_addr &&
           a->sin_port        == b->sin_port;
}

const char *net_addr_str(const struct sockaddr_in *a, char *buf, size_t cap)
{
    char ip[INET_ADDRSTRLEN];
    if (inet_ntop(AF_INET, &a->sin_addr, ip, sizeof ip) == NULL)
        snprintf(ip, sizeof ip, "?");
    snprintf(buf, cap, "%s:%u", ip, ntohs(a->sin_port));
    return buf;
}


/**
 * Parse a port number from a string.
 * atoi would turn "abc" into 0, which makes the kernel pick a random port,
 * and the uint16_t cast turns 70000 into 4464. Same rule as the sender. 

 * @param s The string to parse.
 * @param out The parsed port number.
 * @return 0 on success, -1 on failure.
 */
int parse_port(const char *s, uint16_t *out)
{
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10); // parse the string as a long integer in base 10

    // v is the parsed value, end points to the first character after the number,
    // and errno is set if an error occurred during parsing
    if (errno != 0 || end == s || *end != '\0' || v < 1 || v > 65535)
        return -1;

    *out = (uint16_t)v;
    return 0;
}
