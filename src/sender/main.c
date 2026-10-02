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
#include <stdbool.h>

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

/**
 * Print the usage message and exit.
 * @param argv0 The program name (argv[0]).
 */
/**
 * Print the usage message and exit.
 * @param argv0 The program name (argv[0]).
 */
static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s <server-ipv4> <path/to/file> [-p PORT]\n", argv0);
}

/**
 * Get the current time in milliseconds.
 * @return The current time in milliseconds.
 */
/**
 * Get the current time in milliseconds.
 * @return The current time in milliseconds.
 */
static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/**
 * Parse a port number from a string.
 * @param s The string to parse.
 * @param out The parsed port number.
 * @return 0 on success, -1 on failure.
 */
/**
 * Parse a port number from a string.
 * @param s The string to parse.
 * @param out The parsed port number.
 * @return 0 on success, -1 on failure.
 */
static int parse_port(const char *s, uint16_t *out)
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

/*
 * The retransmission seam, shared by the handshake and (later) the data loop.
 *
 * Sends pkt, then waits up to `rto` ms for a valid reply of type expect_type
 * from `peer`. On timeout it retransmits the identical datagram and doubles
 * rto (capped at UFT_RTO_MAX_MS). Gives up after UFT_MAX_RETRIES consecutive
 * timeouts.
 *
 * Datagrams from other peers, failing validation, or of an unexpected type
 * are ignored and do NOT extend the deadline: it is tracked here with a
 * monotonic clock, because SO_RCVTIMEO alone restarts on every recvfrom.
 *
 * Compares the session ID and sequence number of the reply to expect_sid and
 * expect_seq. If expect_sid is 0, the session ID is not checked.
 *
 *
 * Returns SENDER_EXIT_OK on success, otherwise a SENDER_EXIT_* code.
 */
static int send_and_await(int fd, const struct sockaddr_in *peer,
                          const uint8_t *pkt, size_t len,
                          uint8_t expect_type, uint64_t expect_seq,
                          uint32_t expect_sid,
                          uft_packet *reply, uint8_t *reply_buf,
                          size_t reply_cap,
                          unsigned long *retransmits)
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

            // handshake: checks if the received packet has the expected session ID and sequence number
            if (reply->session_id != expect_sid && expect_sid != 0)
            {
                LOG_WARN("reply has unexpected session ID: expected %08x, got %08x",
                         expect_sid, reply->session_id);
                continue; // ignore this packet because it has an unexpected session ID and keep waiting
            }

            // checks if the received packet is an error message from the server
            if (reply->type == UFT_ERR)
            {
                uint16_t code = 0;
                char msg[201];
                msg[0] = '\0';

                if (uft_parse_err(reply, &code, msg, sizeof msg) != 0)
                {
                    LOG_ERROR("malformed ERR from receiver");
                    return SENDER_EXIT_PROTOCOL;
                }

                msg[sizeof msg - 1] = '\0';
                LOG_ERROR("server refused the transfer: code %u (%s)", code, msg);
                return SENDER_EXIT_REFUSED; // exit on server refusal
            }

            // checks if the received packet is of the expected type
            if (reply->type != expect_type || reply->seq != expect_seq)
            {
                // Compares the type and sequence number of the received packet with the expected values.
                // If they do not match, it logs a warning and continues waiting for the correct packet.
                // This is important to ensure that the sender only processes valid responses from the
                // receiver, maintaining the integrity of the communication protocol.
                // catches stale ACKs or unexpected packet types, which may indicate a protocol error or a misbehaving peer
                LOG_WARN("ignoring %s seq %" PRIu64 " (want %s seq %" PRIu64 ")",
                         uft_type_name(reply->type), reply->seq,
                         uft_type_name(expect_type), expect_seq);
                continue; // ignore this packet because it is not the expected type and keep waiting
            }

            return SENDER_EXIT_OK; // success, received the expected packet
        }

        LOG_WARN("timeout after %u ms (attempt %d/%d)", rto, attempt, UFT_MAX_RETRIES);
        if (retransmits != NULL && attempt < UFT_MAX_RETRIES)
            (*retransmits)++; // increment retransmission count if pointer is provided

        // exponential backoff for the next attempt, limited to UFT_RTO_MAX_MS
        rto = (rto * 2 > UFT_RTO_MAX_MS) ? UFT_RTO_MAX_MS : rto * 2;
    }

    LOG_ERROR("no reply after %d attempts, giving up; "
              "the partial upload is resumable, run the sender again",
              UFT_MAX_RETRIES);

    return SENDER_EXIT_TIMEOUT; // failed after maximum retries
}

/**
 * Parses the command-line arguments.
 * @param argc The number of command-line arguments.
 * @param argv The array of command-line arguments.
 * @param server_ip A pointer to the server IP address.
 * @param path A pointer to the file path.
 * @param port A pointer to the port number.
 * @return 0 on success, or a negative error code on failure.
 */
/**
 * Parses the command-line arguments.
 * @param argc The number of command-line arguments.
 * @param argv The array of command-line arguments.
 * @param server_ip A pointer to the server IP address.
 * @param path A pointer to the file path.
 * @param port A pointer to the port number.
 * @return 0 on success, or a negative error code on failure.
 */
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
/*
 * Opens the input file for reading.
 * @param path The path to the file.
 * @param file_fd A pointer to the file descriptor.
 * @return 0 on success, or a negative error code on failure.
 */
static int open_input_file(const char *path, int *file_fd)
{
    int fd = open(path, O_RDONLY); // open the file for reading only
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

/* Returns the number of blocks needed to store a file of the given size.
 * If the file is empty, returns 0
 */
static uint64_t blocks_for(uint64_t file_size, uint16_t block_size)
{
    return (file_size + block_size - 1) / block_size;
}

/* Validates the HELLO_ACK received from the receiver, in the uft_hello_ack structure.
 * The HELLO_ACK comes from the network: check it before using it.
 * session_id 0 is reserved for HELLO, and send_and_await skips the session
 * check when expect_sid == 0, so a 0 here would silently disable filtering.
 * data_port 0 is invalid, and block_size 0 or > UFT_BLOCK_SIZE is invalid.
 *
 * @param ack The uft_hello_ack structure to validate.
 * @return SENDER_EXIT_OK on success, otherwise a SENDER_EXIT_* code.
 */
static int validate_ack(const uft_hello_ack *ack)
{
    if (ack->session_id == 0)
    {
        LOG_ERROR("HELLO_ACK carries session_id 0");
        return SENDER_EXIT_PROTOCOL;
    }
    if (ack->data_port == 0)
    {
        LOG_ERROR("HELLO_ACK carries an invalid data port");
        return SENDER_EXIT_PROTOCOL;
    }
    if (ack->block_size == 0 || ack->block_size > UFT_BLOCK_SIZE)
    {
        LOG_ERROR("HELLO_ACK carries an invalid block size %u", ack->block_size);
        return SENDER_EXIT_PROTOCOL;
    }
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

/** Sends a single block of the file to the receiver.
 *
 * Reads block n and sends it as DATA seq=n, then waits for ACK seq=n.
 * Memory: two datagram buffers and one block, all on the stack. The file is
 * only touched through pread at an explicit offset, never loaded whole.
 *
 * @param fd The socket file descriptor.
 * @param peer The receiver's address.
 * @param file_fd The file descriptor of the file to send.
 * @param sid The session ID.
 * @param n The block number.
 * @param block_size The size of each block.
 * @param file_size The total size of the file.
 * @param retransmits A pointer to the number of retransmissions.
 * @return SENDER_EXIT_OK on success, otherwise a SENDER_EXIT_* code.
 */
static int send_block(int fd, const struct sockaddr_in *peer, int file_fd,
                      uint32_t sid, uint64_t n, uint16_t block_size,
                      uint64_t file_size, unsigned long *retransmits)
{
    uint8_t payload[UFT_BLOCK_SIZE];
    uint8_t out[UFT_MAX_DATAGRAM];
    uint8_t in[UFT_MAX_DATAGRAM];

    // calculate offset in the file for block n; the last block may be smaller
    // than block_size, so we calculate the remaining bytes to read and adjust
    // the length accordingly.
    uint64_t off = n * block_size;                                        // calculate offset in the file for block n;
    uint64_t remaining = file_size - off;                                 // remaining bytes to read
    size_t len = remaining < block_size ? (size_t)remaining : block_size; // adjust length for the last block

    /* pread may return short: loop on the remainder. */
    size_t got = 0;
    while (got < len)
    {
        ssize_t r = pread(file_fd, payload + got, len - got, (off_t)(off + got)); // read the block from the file at the calculated offset
        if (r < 0)
        {
            if (errno == EINTR)
                continue;
            LOG_ERROR("read block %" PRIu64 ": %s", n, strerror(errno));
            return SENDER_EXIT_FILE_IO;
        }
        if (r == 0)
        {
            LOG_ERROR("file shrank while sending (block %" PRIu64 ")", n);
            return SENDER_EXIT_FILE_IO;
        }
        if ((size_t)r > len - got)      /* never true on POSIX; tells gcc 15 the bound */
            r = (ssize_t)(len - got);
        got += (size_t)r;
    }

    uft_packet p = {
        .type = UFT_DATA,
        .flags = 0,
        .payload_len = (uint16_t)len,
        .session_id = sid,
        .seq = n,
        .payload = payload};

    /** Pack the DATA packet. */
    ssize_t plen = uft_pack(&p, out, sizeof out);
    if (plen < 0)
    {
        LOG_ERROR("failed to pack DATA %" PRIu64, n);
        return SENDER_EXIT_PROTOCOL;
    }

    /* ACK seq=n confirms block n. A delayed ACK n-1 does not match and is
     * ignored inside send_and_await without touching its deadline. */
    uft_packet reply;
    uint8_t reply_buf[UFT_MAX_DATAGRAM];
    return send_and_await(fd, peer, out, (size_t)plen,
                          UFT_ACK, n, sid,
                          &reply, in, sizeof reply_buf, retransmits);
}

static void print_progress(uint64_t sent_bytes, uint64_t file_size,
                           uint64_t t0, unsigned long retx)
{
    double secs = (double)(now_ms() - t0) / 1000.0;
    double mbps = secs > 0 ? ((double)sent_bytes / 1048576.0) / secs : 0.0;
    double pct = file_size ? 100.0 * (double)sent_bytes / (double)file_size : 100.0;
    fprintf(stdout, "\r%5.1f%%  %6.2f MB/s  retransmissions: %lu", pct, mbps, retx);
    fflush(stdout);
}

/* This function implements the main loop of the sender, which is a
 * stop-and-wait protocol. It sends one block at a time and waits for an
 * acknowledgment before sending the next block. The function takes care of
 * validating the block size and resume point, and it also handles progress
 * reporting to the user.
 *
 * Stop-and-wait loop: at most one unacknowledged DATA exists at any moment.
 * Block n+1 is only sent after ACK n arrived. RTO and retry count live
 * inside send_and_await, so each block starts again from 500 ms.
 *
 * @param fd The socket file descriptor.
 * @param peer The receiver's address.
 * @param file_fd The file descriptor of the file to send.
 * @param session_id The session ID.
 * @param file_size The total size of the file.
 * @param block_size The size of each block.
 * @param resume_from The block number to resume from.
 * @return SENDER_EXIT_OK on success, otherwise a SENDER_EXIT_* code.
 */
static int sender_run(int fd, const struct sockaddr_in *peer, int file_fd,
                      uint32_t session_id, uint64_t file_size,
                      uint16_t block_size, uint64_t resume_from,
                      unsigned long *retx)
{
    uint64_t total_blocks = blocks_for(file_size, block_size); // total number of blocks to send file
    if (resume_from > total_blocks)
    {
        LOG_ERROR("resume_from %" PRIu64 " is beyond the file (%" PRIu64 " blocks)",
                  resume_from, total_blocks);
        return SENDER_EXIT_PROTOCOL;
    }

    if (resume_from == total_blocks)
    {
        LOG_INFO("no blocks to send (%" PRIu64 " blocks, resume_from %" PRIu64 ")",
                 total_blocks, resume_from);
        return SENDER_EXIT_OK;
    }

    const bool tty = isatty(STDOUT_FILENO);                 // check if the output is a terminal for progress reporting
    const uint64_t resume_bytes = resume_from * block_size; // bytes already sent
    const uint64_t to_send = file_size - resume_bytes;      // bytes left to send
    const uint64_t t0 = now_ms();                           // start time for progress reporting
    uint64_t last_draw = 0;                                 // last time progress was drawn

    for (uint64_t n = resume_from; n < total_blocks; n++)
    {
        int rc = send_block(fd, peer, file_fd, session_id, n, block_size,
                            file_size, retx);

        if (rc != SENDER_EXIT_OK)
        {
            if (tty)
                fputc('\n', stdout); // print a newline if the output is a terminal
            return rc;               // exit on error
        }

        uint64_t now = now_ms();

        // Print progress every 100 ms or on the last block
        if (tty && (now - last_draw >= 100 || n + 1 == total_blocks))
        {
            uint64_t upto = (n + 1) * block_size; // bytes sent so far

            if (upto > file_size)
                upto = file_size; // cap to total file size

            print_progress(upto, file_size, t0, *retx); // print progress
            last_draw = now;                            // update last draw time
        }
    }

    if (tty)
        fputc('\n', stdout); // print a newline at the end if the output is a terminal

    double secs = (double)(now_ms() - t0) / 1000.0;

    LOG_INFO("all blocks acknowledged: %" PRIu64 " bytes in %.2f s (%.2f MB/s), "
             "%lu retransmissions",
             to_send, secs,
             secs > 0 ? ((double)to_send / 1048576.0) / secs : 0.0, *retx);
    return SENDER_EXIT_OK; // success
}


/* 
 * Send a FIN packet to the receiver and await a FIN_ACK.
 * 
 * FIN carries seq = total_blocks and the receiver answers FIN_ACK with the
 * same seq. Same retransmission policy as DATA, same function.
 * Failures at this stage arrive as ERR, which send_and_await already turns
 * into SENDER_EXIT_REFUSED. A non-zero status is treated as failure anyway.
 * 
 * @param fd The socket file descriptor.
 * @param peer The receiver's address.
 * @param sid The session ID.
 * @param total_blocks The total number of blocks sent.
 * @param retx A pointer to the number of retransmissions.
 * @return SENDER_EXIT_OK on success, otherwise a SENDER_EXIT_* code.
 */
static int send_fin(int fd, const struct sockaddr_in *peer, uint32_t sid,
                    uint64_t total_blocks, unsigned long *retx)
{
    uint8_t out[UFT_HEADER_SIZE]; // buffer for the FIN packet
    uint8_t reply_buf[UFT_MAX_DATAGRAM]; // buffer for the reply packet
    uft_packet reply; 

    uft_packet p = {
        .type = UFT_FIN,
        .session_id = sid,
        .seq = total_blocks};

    ssize_t plen = uft_pack(&p, out, sizeof out); // pack the FIN packet into the out buffer
    if (plen < 0)
    {
        LOG_ERROR("failed to pack FIN");
        return SENDER_EXIT_PROTOCOL;
    }

    LOG_INFO("sending FIN (%" PRIu64 " blocks)", total_blocks);

    // send the FIN packet and wait for a FIN_ACK reply
    int rc = send_and_await(fd, peer, out, (size_t)plen,
                            UFT_FIN_ACK, total_blocks, sid,
                            &reply, reply_buf, sizeof reply_buf, retx);

    if (rc != SENDER_EXIT_OK)
        return rc;

    if (reply.payload_len < 2)
    {
        LOG_ERROR("FIN_ACK without a status field");
        return SENDER_EXIT_PROTOCOL;
    }
    uint16_t status = (uint16_t)((reply.payload[0] << 8) | reply.payload[1]);
    if (status != 0)
    {
        LOG_ERROR("receiver reported failure at FIN, status %u", status);
        return SENDER_EXIT_REFUSED;
    }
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
    unsigned long retx = 0; /* retransmissions across the whole run (data + FIN) */

    int rc = parse_args(argc, argv, &server_ip, &path, &port);
    if (rc != SENDER_EXIT_OK)
        return rc;

    rc = open_input_file(path, &file_fd);
    if (rc != SENDER_EXIT_OK)
        return rc;

    rc = build_hello(file_fd, path, &hello);
    if (rc != SENDER_EXIT_OK)
        goto done;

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
                        UFT_HELLO_ACK, 0, 0,
                        &reply, in, sizeof in, NULL);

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

    rc = validate_ack(&ack);
    if (rc != SENDER_EXIT_OK)
        goto done;

    /* From here on, everything is sent to the ephemeral port. The same
    socket is used; The receiver child process pins our source address and port. */

    peer.sin_port = htons(ack.data_port);
    LOG_INFO("switching to data port %u", ack.data_port);

    if (hello.file_size == 0)
        LOG_INFO("file is empty, going straight to FIN");
        
    rc = sender_run(fd, &peer, file_fd, ack.session_id,
                    hello.file_size, ack.block_size, ack.resume_from, &retx);

    if (rc != SENDER_EXIT_OK)
        goto done;
    
    
    /* Phase 4: FIN. Without it the receiver never renames the .part into
     * the final file. */
    rc = send_fin(fd, &peer, ack.session_id,
                  blocks_for(hello.file_size, ack.block_size), &retx);
    if (rc != SENDER_EXIT_OK)
        goto done;

    LOG_INFO("upload complete: %s stored on the receiver (%lu retransmissions)",
             hello.name, retx);

done:
    if (fd >= 0)
        close(fd);
    close(file_fd);
    return rc;
}
