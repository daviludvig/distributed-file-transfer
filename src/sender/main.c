/*
 * INE5418 - Distributed Computing - 2026/2
 * Assignment 1: Distributed File Transfer
 *
 * Davi Ludvig Longen Machado    (23100473)
 * Clara Rosa Oliveira Goncalves (22103511)
 * Julia Macedo de Castro        (23250860)
 *
 * Upload client.
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L /* clock_gettime under -std=c11 */
#endif

#include "common/crc32.h"
#include "common/log.h"
#include "common/net.h"
#include "common/protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_FILE_SIZE (1024ULL * 1024ULL * 1024ULL) /* 1 GiB, per the brief */

enum sender_exit
{
    SENDER_EXIT_OK = 0,
    SENDER_EXIT_USAGE = 2,
    SENDER_EXIT_FILE_NOT_FOUND = 3,
    SENDER_EXIT_FILE_PERMISSION = 4,
    SENDER_EXIT_NOT_REGULAR = 5,
    SENDER_EXIT_FILE_IO = 6, /* open/fstat/read failed otherwise */
    SENDER_EXIT_FILE_TOO_LARGE = 7,
    SENDER_EXIT_BAD_NAME = 8,
    SENDER_EXIT_NET = 9,      /* socket, resolve, send, recv */
    SENDER_EXIT_TIMEOUT = 10, /* retries exhausted */
    SENDER_EXIT_REFUSED = 11, /* receiver answered UFT_ERR */
    SENDER_EXIT_PROTOCOL = 12 /* malformed reply */
};

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s <server-ipv4> <path/to/file> [-p PORT]\n", argv0);
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int parse_port(const char *s, uint16_t *out)
{
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < 1 || v > 65535)
        return -1;
    *out = (uint16_t)v;
    return 0;
}

/*
 * The retransmission seam. Today it sends once and waits once; issue #7 puts
 * the retry loop and the exponential backoff inside this body without
 * touching the signature or any call site.

    Rules:
    * Start at UFT_RTO_INITIAL_MS (500). On each timeout, retransmit the
    identical datagram and set rto = min(rto * 2, UFT_RTO_MAX_MS) (4000).
    * Give up after UFT_MAX_RETRIES (10) consecutive timeouts, returning
    non-zero with a message saying the partial upload is resumable.
    * Apply the new timeout with net_set_rcv_timeout(fd, rto) before each wait.
    * A reply from a different peer, or one that fails uft_unpack, is not a
    timeout: ignore it and keep waiting on the same deadline.
 */
static int send_and_await(int fd, const struct sockaddr_in *peer,
                          const uint8_t *pkt, size_t len,
                          uint8_t expect_type,
                          uint8_t *reply_buf, size_t reply_cap,
                          uft_packet *reply)
{
    unsigned rto = UFT_RTO_INITIAL_MS; // initial 500ms

    for (int attempt = 1; attempt <= UFT_MAX_RETRIES; attempt++)
    { // retries 10 times
        if (net_send(fd, peer, pkt, len) < 0)
        {
            LOG_ERROR("failed to send packet: %s, attempt %d/%d", strerror(errno), attempt, UFT_MAX_RETRIES);
            return SENDER_EXIT_NET; // exit on send error
        }

        const uint64_t deadline = now_ms() + rto;

        for (;;)
        { // wait for a reply during rto window
            uint64_t now = now_ms();
            if (now >= deadline)
                break; // timeout, exit inner loop to retry

            if (net_set_rcv_timeout(fd, (unsigned)(deadline - now)) != 0)
            {
                LOG_ERROR("failed to set receive timeout: %s", strerror(errno));
                return SENDER_EXIT_NET;
            }

            struct sockaddr_in from;
            ssize_t n = net_recv(fd, &from, reply_buf, reply_cap); // sends the packet and waits for ACK

            if (n < 0)
            {
                LOG_ERROR("failed to receive packet: %s", strerror(errno));
                return SENDER_EXIT_NET;
            }

            if (n == 0)
                break; // timeout, exit inner loop to retry

            if (!net_same_peer(&from, peer))
            {
                LOG_WARN("ignoring datagram from an unexpected peer");
                continue; // ignore this packet and keep waiting, at least until the socket timeout expires
            }

            // tries to unpack the received packet and validate it
            int rc = uft_unpack(reply_buf, (size_t)n, reply);
            if (rc != 0)
            {
                LOG_WARN("reply failed validation (code %d)", rc);
                continue; // ignore this packet because it failed validation and keep waiting
            }

            // checks if the received packet is an error message from the server
            if (reply->type == UFT_ERR)
            {
                uint16_t code = 0;
                if (reply->payload_len >= 2)
                {
                    code = (uint16_t)((reply->payload[0] << 8) | reply->payload[1]);
                }
                LOG_ERROR("server refused the transfer, error code %u", code);
                return SENDER_EXIT_REFUSED; // exit on server refusal
            }

            // checks if the received packet is of the expected type
            if (reply->type != expect_type)
            {
                LOG_WARN("expected %s, got %s",
                          uft_type_name(expect_type), uft_type_name(reply->type));
                continue; // ignore this packet because it is not the expected type and keep waiting
            }

            return SENDER_EXIT_OK; // success, received the expected packet
        }

        LOG_WARN("timeout after %u ms (attempt %d/%d)", rto, attempt, UFT_MAX_RETRIES);

        // exponential backoff for the next attempt, limited to UFT_RTO_MAX_MS
        rto = (rto * 2 > UFT_RTO_MAX_MS) ? UFT_RTO_MAX_MS : rto * 2;
    }

    LOG_ERROR("maximum retries reached (%d), giving up", UFT_MAX_RETRIES);
    return SENDER_EXIT_TIMEOUT; // failed after maximum retries
}

static int parse_args(int argc, char **argv,
                      const char **server_ip, const char **path,
                      uint16_t *port)
{
    if (argc < 3)
    {
        usage(argv[0]);
        return SENDER_EXIT_USAGE;
    }

    *server_ip = argv[1];
    *path = argv[2];
    *port = UFT_DEFAULT_PORT;

    for (int i = 3; i < argc; i++)
    {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc &&
            parse_port(argv[i + 1], port) == 0)
        {
            i++;
        }
        else
        {
            usage(argv[0]);
            return SENDER_EXIT_USAGE;
        }
    }
    return SENDER_EXIT_OK;
}

static int open_input_file(const char *path, int *file_fd)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        if (errno == ENOENT)
        {
            LOG_ERROR("file not found: %s", path);
            return SENDER_EXIT_FILE_NOT_FOUND;
        }
        if (errno == EACCES)
        {
            LOG_ERROR("permission denied: %s", path);
            return SENDER_EXIT_FILE_PERMISSION;
        }
        LOG_ERROR("cannot open %s: %s", path, strerror(errno));
        return SENDER_EXIT_FILE_IO;
    }

    struct stat st;
    if (fstat(fd, &st) != 0)
    {
        LOG_ERROR("fstat %s: %s", path, strerror(errno));
        close(fd);
        return SENDER_EXIT_FILE_IO;
    }
    if (!S_ISREG(st.st_mode))
    {
        LOG_ERROR("%s is not a regular file", path);
        close(fd);
        return SENDER_EXIT_NOT_REGULAR;
    }
    if ((uint64_t)st.st_size > MAX_FILE_SIZE)
    {
        LOG_ERROR("file is larger than 1 GiB");
        close(fd);
        return SENDER_EXIT_FILE_TOO_LARGE;
    }

    *file_fd = fd;
    return SENDER_EXIT_OK;
}

static int build_hello(int file_fd, const char *path, uft_hello *hello)
{
    memset(hello, 0, sizeof *hello);
    hello->block_size = UFT_BLOCK_SIZE;

    if (crc32_file(file_fd, &hello->file_size, &hello->file_crc32) != 0)
    {
        LOG_ERROR("reading %s: %s", path, strerror(errno));
        return SENDER_EXIT_FILE_IO;
    }
    if (hello->file_size > MAX_FILE_SIZE)
    { /* grew while hashing */
        LOG_ERROR("file is larger than 1 GiB");
        return SENDER_EXIT_FILE_TOO_LARGE;
    }

    const char *base = strrchr(path, '/');
    base = (base != NULL) ? base + 1 : path;
    if (*base == '\0' || strlen(base) > UFT_MAX_NAME_LEN)
    {
        LOG_ERROR("cannot derive a valid file name from %s", path);
        return SENDER_EXIT_BAD_NAME;
    }
    snprintf(hello->name, sizeof hello->name, "%s", base);
    return SENDER_EXIT_OK;
}

int main(int argc, char **argv)
{
    uft_log_init("sender");
    net_init_failure_injection();

    const char *server_ip, *path;
    uint16_t port;
    int file_fd = -1;
    int fd = -1;
    uft_hello hello;
    struct sockaddr_in peer;
    uint8_t out[UFT_MAX_DATAGRAM];
    uint8_t in[UFT_MAX_DATAGRAM];
    uft_packet reply;
    uft_hello_ack ack;
    ssize_t len;

    int rc = parse_args(argc, argv, &server_ip, &path, &port);
    if (rc != SENDER_EXIT_OK) return rc;

    rc = open_input_file(path, &file_fd);
    if (rc != SENDER_EXIT_OK) return rc;

    rc = build_hello(file_fd, path, &hello);
    if (rc != SENDER_EXIT_OK) goto done;

    LOG_INFO("file %s: %" PRIu64 " bytes, crc32=%08x",
             hello.name, hello.file_size, hello.file_crc32);

    fd = net_udp_socket();
    if (fd < 0)
    {
        rc = SENDER_EXIT_NET;
        goto done;
    }

    if (net_resolve(server_ip, port, &peer) != 0)
    {
        rc = SENDER_EXIT_NET;
        goto done;
    }

    len = uft_pack_hello(out, sizeof out, &hello);
    if (len < 0)
    {
        LOG_ERROR("failed to pack HELLO");
        rc = SENDER_EXIT_PROTOCOL;
        goto done;
    }

    LOG_INFO("sending HELLO to %s:%u", server_ip, port);

    rc = send_and_await(fd, &peer, out, (size_t)len,
                    UFT_HELLO_ACK, in, sizeof in, &reply);
    if (rc != SENDER_EXIT_OK)
        goto done;

    if (uft_parse_hello_ack(&reply, &ack) != 0)
    {
        LOG_ERROR("malformed HELLO_ACK");
        rc = SENDER_EXIT_PROTOCOL;
        goto done;
    }

    LOG_INFO("HELLO_ACK: session=%08x data_port=%u block_size=%u "
             "resume_from=%" PRIu64,
             ack.session_id, ack.data_port, ack.block_size, ack.resume_from);

    if (ack.data_port == 0)
    {
        LOG_ERROR("HELLO_ACK carries an invalid data port");
        rc = SENDER_EXIT_PROTOCOL;
        goto done;
    }
    peer.sin_port = htons(ack.data_port);
    LOG_INFO("switching to data port %u", ack.data_port);

    if (hello.file_size == 0)
    {
        LOG_INFO("file is empty, skipping data loop");
        /* TODO(#9): jump straight to FIN */
    }
    else
    {
        /* TODO(#18 step 7): rebuild `peer` with ack.data_port, then
         *   for (n = ack.resume_from; n < total_blocks; n++) send_block(...);
         * followed by FIN / FIN_ACK. */
        LOG_INFO("handshake complete; data transfer not implemented yet");
    }

done:
    if (fd >= 0)
        close(fd);
    close(file_fd);
    return rc;
}
