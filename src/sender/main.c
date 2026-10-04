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
#include "sender/xfer.h"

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

/**
 * Print the usage message and exit.
 * @param argv0 The program name (argv[0]).
 */
static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s <server-ipv4> <path/to/file> [-p PORT]\n", argv0);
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
 * @return 0 on success, or a specific SENDER_EXIT_* code on failure.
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

/*
 * Builds the uft_hello structure for the file to be sent.
 * Computes the CRC32 checksum of the file and stores it in the uft_hello structure.
 * Validates the file size and name, and returns an appropriate SENDER_EXIT_* code on failure.
 *
 * @param file_fd The file descriptor of the file to be sent.
 * @param path The path to the file to be sent.
 * @param hello A pointer to the uft_hello structure to be filled.
 * @return SENDER_EXIT_OK on success, otherwise a SENDER_EXIT_* code.
 */
static int build_hello(int file_fd, const char *path, uft_hello *hello)
{
    memset(hello, 0, sizeof *hello); // initialize the uft_hello structure to zero
    hello->block_size = UFT_BLOCK_SIZE;

    // compute the CRC32 checksum of the file and store the file size and checksum in
    // the uft_hello structure
    if (crc32_file(file_fd, &hello->file_size, &hello->file_crc32) != 0)
    {
        LOG_ERROR("reading %s: %s", path, strerror(errno));
        return SENDER_EXIT_FILE_IO;
    }

    // validate the file size
    if (hello->file_size > MAX_FILE_SIZE)
    { /* grew while hashing */
        LOG_ERROR("file is larger than 1 GiB");
        return SENDER_EXIT_FILE_TOO_LARGE;
    }

    const char *base = strrchr(path, '/'); // find the last occurrence of '/' in the file path to extract the base name
    base = (base != NULL) ? base + 1 : path;
    if (*base == '\0' || strlen(base) > UFT_MAX_NAME_LEN) // validate the base name length
    {
        LOG_ERROR("cannot derive a valid file name from %s", path);
        return SENDER_EXIT_BAD_NAME;
    }

    snprintf(hello->name, sizeof hello->name, "%s", base); // copy the base name into the uft_hello structure
    return SENDER_EXIT_OK;
}

/* This function performs the handshake with the receiver by sending a HELLO packet and awaiting a HELLO_ACK.
 * It handles retries in case of SESSION_BUSY responses, with exponential backoff.
 * On success, it fills the uft_hello_ack structure with the received data and updates the peer address to the ephemeral data port.
 *
 * @param fd The socket file descriptor.
 * @param peer A pointer to the sockaddr_in structure containing the receiver's address.
 * @param hello A pointer to the uft_hello structure containing the HELLO packet data.
 * @param ack A pointer to the uft_hello_ack structure where the received HELLO_ACK will be stored.
 * @return SENDER_EXIT_OK on success, otherwise a SENDER_EXIT_* code.

 * HELLO -> HELLO_ACK on the control port. On SESSION_BUSY the HELLO is
 * resent after a backoff, from a NEW socket: the receiver replays the
 * HELLO_ACK of a known (ip, port, file) tuple, so reusing the source port
 * would not be seen as a new client. *fd may therefore change.
 * On success, *peer already points to the ephemeral data port. */
static int do_handshake(int *fd, struct sockaddr_in *peer, const uft_hello *hello,
                        uft_hello_ack *ack)
{
    uint8_t out[UFT_MAX_DATAGRAM];
    uint8_t in[UFT_MAX_DATAGRAM];
    uft_packet reply;

    // Send the HELLO packet and await a HELLO_ACK.
    ssize_t len = uft_pack_hello(out, sizeof out, hello);

    if (len < 0)
    {
        LOG_ERROR("failed to pack HELLO");
        return SENDER_EXIT_PROTOCOL;
    }

    unsigned int rto = UFT_RTO_INITIAL_MS; // initial 500ms

    for (int attempt = 1;; attempt++)
    {
        int rc = send_and_await(*fd, peer, out, (size_t)len,
                                UFT_HELLO_ACK, 0, 0,
                                &reply, in, sizeof in, NULL);

        if (rc == SENDER_EXIT_OK)
        {
            if (uft_parse_hello_ack(&reply, ack) != 0)
            {
                LOG_ERROR("malformed HELLO_ACK");
                return SENDER_EXIT_PROTOCOL;
            }
            LOG_INFO("HELLO_ACK: session=%08x data_port=%u block_size=%u "
                     "resume_from=%" PRIu64,
                     ack->session_id, ack->data_port, ack->block_size,
                     ack->resume_from);

            rc = validate_ack(ack);
            if (rc != SENDER_EXIT_OK)
                return rc;

            peer->sin_port = htons(ack->data_port); // update the peer address to the ephemeral data port
            LOG_INFO("switching to data port %u", ack->data_port);
            return SENDER_EXIT_OK;                  // success, received the expected packet
        }

        if (rc != SENDER_EXIT_REFUSED)
            return rc;

        /* An ERR arrived, so `reply` is valid. Which one? */
        uint16_t code = 0;
        char msg[201];
        msg[0] = '\0';

        if (uft_parse_err(&reply, &code, msg, sizeof msg) != 0)
            return SENDER_EXIT_PROTOCOL;

        msg[sizeof msg - 1] = '\0';

        if (code != UFT_ERR_SESSION_BUSY)
            return SENDER_EXIT_REFUSED; /* exit 11 at once */

        if (attempt >= UFT_MAX_RETRIES)
        {
            LOG_ERROR("receiver still busy after %d attempts: %s", attempt, msg);
            return SENDER_EXIT_REFUSED;
        }

        LOG_WARN("receiver busy (%s), retrying in %u ms (attempt %d/%d)",
                 msg, rto, attempt, UFT_MAX_RETRIES);

        // sleep for the current RTO duration before retrying
        struct timespec ts = {
            .tv_sec = rto / 1000,
            .tv_nsec = (rto % 1000) * 1000000};
        nanosleep(&ts, NULL);

        rto = (rto * 2 > UFT_RTO_MAX_MS) ? UFT_RTO_MAX_MS : rto * 2;

        /* New source port for the retry. */
        close(*fd);
        *fd = net_udp_socket();
        if (*fd < 0)
            return SENDER_EXIT_NET;
    }
}

static int init_sender(int argc, char **argv, const char **server_ip,
                       const char **path, uint16_t *port, int *file_fd,
                       int *fd, struct sockaddr_in *peer, uft_hello *hello)
{
    int rc = parse_args(argc, argv, server_ip, path, port);
    if (rc != SENDER_EXIT_OK)
        return rc;

    rc = open_input_file(*path, file_fd);
    if (rc != SENDER_EXIT_OK)
        return rc;

    rc = build_hello(*file_fd, *path, hello);
    if (rc != SENDER_EXIT_OK)
    {
        close(*file_fd);
        return rc;
    }

    *fd = net_udp_socket();
    if (*fd < 0)
    {
        close(*file_fd);
        return SENDER_EXIT_NET;
    }

    if (net_resolve(*server_ip, *port, peer) != 0)
    {
        close(*fd);
        close(*file_fd);
        return SENDER_EXIT_NET;
    }

    return SENDER_EXIT_OK;
}

int main(int argc, char **argv)
{
    uft_log_init("sender");       // initialize the logging system with the prefix "sender"
    net_init_failure_injection(); // initialize the network failure injection system for testing purposes

    const char *server_ip, *path;
    uint16_t port;
    int file_fd = -1;
    int fd = -1;
    uft_hello hello;
    struct sockaddr_in peer;
    uft_hello_ack ack;
    unsigned long retx = 0; /* retransmissions across the whole run (data + FIN) */

    int rc = init_sender(argc, argv, &server_ip, &path, &port, &file_fd, &fd, &peer, &hello);
    if (rc != SENDER_EXIT_OK)
        return rc;

    LOG_INFO("file %s: %" PRIu64 " bytes, crc32=%08x",
             hello.name, hello.file_size, hello.file_crc32);

    LOG_INFO("sending HELLO to %s:%u", server_ip, port);
    rc = do_handshake(&fd, &peer, &hello, &ack);
    if (rc != SENDER_EXIT_OK)
        goto done;

    if (hello.file_size == 0)
        LOG_INFO("file is empty, going straight to FIN");

    rc = sender_run(fd, &peer, file_fd, ack.session_id,
                    hello.file_size, ack.block_size, ack.resume_from, &retx);

    if (rc != SENDER_EXIT_OK)
        goto done;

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
