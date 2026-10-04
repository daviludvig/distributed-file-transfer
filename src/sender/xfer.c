
#include "xfer.h"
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


/* Returns the number of blocks needed to store a file of the given size.
 * If the file is empty, returns 0
 */
uint64_t blocks_for(uint64_t file_size, uint16_t block_size)
{
    return (file_size + block_size - 1) / block_size;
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
int send_and_await(int fd, const struct sockaddr_in *peer,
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
            ssize_t n = net_recv(fd, &from, reply_buf, reply_cap); 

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

                /* Busy is temporary (the file is in use, or the receiver is
                 * at its session limit): let main() try again later. */
                if (code == UFT_ERR_SESSION_BUSY)
                {
                    LOG_WARN("receiver busy: %s", msg);
                    return SENDER_BUSY;
                }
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
        if ((size_t)r > len - got) /* never true on POSIX; tells gcc 15 the bound */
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
int sender_run(int fd, const struct sockaddr_in *peer, int file_fd,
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
int send_fin(int fd, const struct sockaddr_in *peer, uint32_t sid,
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
