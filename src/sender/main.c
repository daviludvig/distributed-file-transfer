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
#include <unistd.h>

#define MAX_FILE_SIZE (1024ULL * 1024ULL * 1024ULL)   /* 1 GiB, per the brief */

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s <server-ipv4> <path/to/file> [-p PORT]\n", argv0);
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

    for (int attempt = 0; attempt < UFT_MAX_RETRIES; attempt++) { // retries 10 times
        if (net_send(fd, peer, pkt, len) < 0) {
            LOG_ERROR("failed to send packet: %s, attempt %d/%d", strerror(errno), attempt, UFT_MAX_RETRIES);
            return -1;
        }

        if (attempt == UFT_MAX_RETRIES) {
            // LOG_ERROR("maximum retries reached (%d), giving up", UFT_MAX_RETRIES);
            // return -1;
            break; // exit the loop after the last attempt
        }

        // applies the new timeout before each wait to the socket, 
        // so that recvfrom will return 0 on timeout after the specified time, 
        // and not block forever.
        if (net_set_rcv_timeout(fd, rto) != 0) { 
            LOG_ERROR("failed to set receive timeout: %s", strerror(errno));
            return -1;
        }

        for (;;) { // wait for a reply during rto window
            struct sockaddr_in from;
            ssize_t n = net_recv(fd, &from, reply_buf, reply_cap); // sends the packet and waits for ACK

            if (n == 0) { // timeout
                LOG_WARN("timeout waiting for %s, attempt %d/%d", uft_type_name(expect_type), attempt + 1, UFT_MAX_RETRIES);
                rto = (rto * 2 > UFT_RTO_MAX_MS) ? UFT_RTO_MAX_MS : rto * 2; // exponential backoff
                break; // exit the inner loop to retry sending the packet
            }

            if (n < 0) {
                LOG_ERROR("failed to receive packet: %s", strerror(errno));
                return -1;
            }

            if (!net_same_peer(&from, peer)) {
                LOG_WARN("ignoring datagram from an unexpected peer");
                continue; // ignore this packet and keep waiting, at least until the socket timeout expires
            }
            
            // tries to unpack the received packet and validate it
            int rc = uft_unpack(reply_buf, (size_t)n, reply);
            if (rc != 0) {
                LOG_ERROR("reply failed validation (code %d)", rc);
                continue; // ignore this packet because it failed validation and keep waiting
            }

            // checks if the received packet is an error message from the server
            if (reply->type == UFT_ERR) {
                uint16_t code = (uint16_t)((reply->payload[0] << 8) | reply->payload[1]);
                LOG_ERROR("server refused the transfer, error code %u", code);
                return -1;
            }

            // checks if the received packet is of the expected type
            if (reply->type != expect_type) {
                LOG_ERROR("expected %s, got %s",
                          uft_type_name(expect_type), uft_type_name(reply->type));
                continue; // ignore this packet because it is not the expected type and keep waiting
            }

            return 0; // success, received the expected reply
        
        }

        LOG_WARN("retrying send-and-await, attempt %d/%d", attempt + 1, UFT_MAX_RETRIES);

        // exponential backoff for the next attempt, limited to UFT_RTO_MAX_MS
        rto = (rto * 2 > UFT_RTO_MAX_MS) ? UFT_RTO_MAX_MS : rto * 2; 

    }

    LOG_ERROR("maximum retries reached (%d), giving up", UFT_MAX_RETRIES);
    return -1; // failed after maximum retries
}

int main(int argc, char **argv)
{
    uft_log_init("sender");
    net_init_failure_injection();

    if (argc < 3) { usage(argv[0]); return 2; }

    const char *server_ip = argv[1];
    const char *path      = argv[2];
    uint16_t    port      = UFT_DEFAULT_PORT;

    int opt;
    while ((opt = getopt(argc - 2, argv + 2, "p:")) != -1) {
        if (opt == 'p') port = (uint16_t)atoi(optarg);
        else { usage(argv[0]); return 2; }
    }

    int file_fd = open(path, O_RDONLY);
    if (file_fd < 0) {
        LOG_ERROR("cannot open %s: %s", path, strerror(errno));
        return 1;
    }

    struct stat st;
    if (fstat(file_fd, &st) != 0) {
        LOG_ERROR("fstat %s: %s", path, strerror(errno));
        return 1;
    }
    if (!S_ISREG(st.st_mode)) {
        LOG_ERROR("%s is not a regular file", path);
        return 1;
    }

    uft_hello hello;
    memset(&hello, 0, sizeof hello);
    hello.block_size = UFT_BLOCK_SIZE;

    /* Streams the file through a 32 kB buffer: size and identity in one pass. */
    if (crc32_file(file_fd, &hello.file_size, &hello.file_crc32) != 0) {
        LOG_ERROR("reading %s: %s", path, strerror(errno));
        return 1;
    }
    if (hello.file_size > MAX_FILE_SIZE) {
        LOG_ERROR("file is larger than 1 GiB");
        return 1;
    }

    /* The receiver must never see a path. Do not use basename(3): the POSIX
     * version may modify its argument and the GNU version differs. */
    const char *base = strrchr(path, '/');
    base = (base != NULL) ? base + 1 : path;
    if (*base == '\0' || strlen(base) > UFT_MAX_NAME_LEN) {
        LOG_ERROR("cannot derive a valid file name from %s", path);
        return 1;
    }
    snprintf(hello.name, sizeof hello.name, "%s", base);

    LOG_INFO("file %s: %" PRIu64 " bytes, crc32=%08x",
             hello.name, hello.file_size, hello.file_crc32);

    int fd = net_udp_socket();
    if (fd < 0) return 1;

    struct sockaddr_in peer;
    if (net_resolve(server_ip, port, &peer) != 0) return 1;
    if (net_set_rcv_timeout(fd, UFT_RTO_INITIAL_MS) != 0) return 1;

    uint8_t out[UFT_MAX_DATAGRAM];
    ssize_t len = uft_pack_hello(out, sizeof out, &hello);
    if (len < 0) {
        LOG_ERROR("failed to pack HELLO");
        return 1;
    }

    LOG_INFO("sending HELLO to %s:%u", server_ip, port);

    uint8_t    in[UFT_MAX_DATAGRAM];
    uft_packet reply;
    if (send_and_await(fd, &peer, out, (size_t)len,
                       UFT_HELLO_ACK, in, sizeof in, &reply) != 0)
        return 1;

    uft_hello_ack ack;
    if (uft_parse_hello_ack(&reply, &ack) != 0) {
        LOG_ERROR("malformed HELLO_ACK");
        return 1;
    }

    LOG_INFO("HELLO_ACK: session=%08x data_port=%u block_size=%u "
             "resume_from=%" PRIu64,
             ack.session_id, ack.data_port, ack.block_size, ack.resume_from);

    /* TODO(#18 step 7): rebuild `peer` with ack.data_port, then
     *   for (n = ack.resume_from; n < total_blocks; n++) send_block(...);
     * followed by FIN / FIN_ACK. */
    LOG_INFO("handshake complete; data transfer not implemented yet");

    close(fd);
    close(file_fd);
    return 0;
}
