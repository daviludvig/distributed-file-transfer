#ifndef UFT_SENDER_XFER_H
#define UFT_SENDER_XFER_H

#include "common/protocol.h"
#include <netinet/in.h>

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
    SENDER_EXIT_PROTOCOL = 12, /* malformed reply */

    /* Internal, never an exit code: the receiver answered SESSION_BUSY.
     * main() retries the whole upload and turns it into REFUSED if the
     * receiver stays busy. */
    SENDER_BUSY = 100
};

uint64_t blocks_for(uint64_t file_size, uint16_t block_size);

int send_and_await(int fd, const struct sockaddr_in *peer,
                   const uint8_t *pkt, size_t len,
                   uint8_t expect_type, uint64_t expect_seq,
                   uint32_t expect_sid,
                   uft_packet *reply, uint8_t *reply_buf,
                   size_t reply_cap, unsigned long *retransmits);

int sender_run(int fd, const struct sockaddr_in *peer, int file_fd,
               uint32_t session_id, uint64_t file_size,
               uint16_t block_size, uint64_t resume_from,
               unsigned long *retx);

int send_fin(int fd, const struct sockaddr_in *peer, uint32_t sid,
             uint64_t total_blocks, unsigned long *retx);

#endif



