
 /*
 * INE5418 - Distributed Computing - 2026/2
 * Assignment 1: Distributed File Transfer
 *
 * Davi Ludvig Longen Machado    (23100473)
 * Clara Rosa Oliveira Goncalves (22103511)
 * Julia Macedo de Castro        (23250860)
 *
 * Upload server. The parent process owns the control port and never blocks
 * on a transfer; each session will run in its own forked child.
 */
#include "common/log.h"
#include "common/net.h"
#include "common/protocol.h"
#include "receiver/meta.h"
#include "receiver/session.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [-p PORT] [-d DIRECTORY]\n", argv0);
    fprintf(stderr, "  defaults: PORT=%d, DIRECTORY=$HOME\n", UFT_DEFAULT_PORT);
}

static uint32_t new_session_id(void)
{
    uint32_t id = 0;
    while (id == 0)  /* zero is reserved for HELLO */
        id = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
    return id;
}

static void send_error(int fd, const struct sockaddr_in *to, uint16_t code,
                       const char *msg)
{
    uint8_t payload[4 + 200];
    size_t  mlen = strlen(msg);
    if (mlen > 200) mlen = 200;

    payload[0] = (uint8_t)(code >> 8);      payload[1] = (uint8_t)code;
    payload[2] = (uint8_t)(mlen >> 8);      payload[3] = (uint8_t)mlen;
    memcpy(payload + 4, msg, mlen);

    uft_packet p = {
        .type = UFT_ERR, .flags = 0,
        .payload_len = (uint16_t)(4 + mlen),
        .session_id = 0, .seq = 0, .payload = payload
    };

    uint8_t out[UFT_MAX_DATAGRAM];
    ssize_t n = uft_pack(&p, out, sizeof out);
    if (n > 0) net_send(fd, to, out, (size_t)n);
}

int main(int argc, char **argv)
{
    uft_log_init("receiver");
    net_init_failure_injection();

    uint16_t    port = UFT_DEFAULT_PORT;
    const char *dir  = getenv("HOME");
    if (dir == NULL) dir = ".";

    int opt;
    while ((opt = getopt(argc, argv, "p:d:h")) != -1) {
        switch (opt) {
            case 'p': port = (uint16_t)atoi(optarg); break;
            case 'd': dir  = optarg;                 break;
            default:  usage(argv[0]); return 2;
        }
    }

    /* Fail now, not after a 1 GB upload. errno separates "missing" from
     * "no permission": the two need different fixes from the operator. */
    if (access(dir, W_OK | X_OK) != 0) {
        if (errno == ENOENT)
            LOG_ERROR("directory %s does not exist", dir);
        else
            LOG_ERROR("directory %s is not usable: %s", dir, strerror(errno));
        return 1;
    }

    int fd = net_udp_socket();
    if (fd < 0) return 1;
    if (net_bind(fd, port) != 0) return 1;

    LOG_INFO("listening on 0.0.0.0:%u, storing in %s", port, dir);

    for (;;) {
        uint8_t            in[UFT_MAX_DATAGRAM];
        struct sockaddr_in from;
        char               who[64];

        ssize_t n = net_recv(fd, &from, in, sizeof in);
        if (n <= 0) continue;   /* no timeout on the control socket */

        net_addr_str(&from, who, sizeof who);

        uft_packet p;
        int rc = uft_unpack(in, (size_t)n, &p);
        if (rc != 0) {
            LOG_WARN("dropping malformed datagram from %s (code %d)", who, rc);
            continue;
        }

        if (p.type != UFT_HELLO) {
            LOG_WARN("unexpected %s from %s on the control port",
                     uft_type_name(p.type), who);
            continue;
        }

        uft_hello hello;
        if (uft_parse_hello(&p, &hello) != 0) {
            LOG_WARN("rejecting malformed HELLO from %s", who);
            send_error(fd, &from, UFT_ERR_BAD_REQUEST, "malformed HELLO");
            continue;
        }

        LOG_INFO("HELLO from %s: name=%s size=%" PRIu64 " crc32=%08x block=%u",
                 who, hello.name, hello.file_size, hello.file_crc32,
                 hello.block_size);

        /* TODO(#18 step 6): bind a data socket on port 0, fork, and let the
         * child call session_run(). Until then, data_port stays 0 and the
         * sender stops after the handshake. */
        uft_hello_ack ack = {
            .session_id  = new_session_id(),
            .data_port   = 0,
            .block_size  = UFT_BLOCK_SIZE,
            .resume_from = resume_point_for(dir, &hello)
        };

        uint8_t out[UFT_MAX_DATAGRAM];
        ssize_t olen = uft_pack_hello_ack(out, sizeof out, &ack);
        if (olen < 0) continue;

        if (net_send(fd, &from, out, (size_t)olen) < 0) continue;

        LOG_INFO("HELLO_ACK to %s: session=%08x port=%u resume_from=%" PRIu64,
                 who, ack.session_id, ack.data_port, ack.resume_from);
    }
}
