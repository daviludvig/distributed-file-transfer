#ifndef UFT_SESSION_H
#define UFT_SESSION_H

#include "common/protocol.h"

#include <netinet/in.h>
#include <stdint.h>

/* Runs in the forked child. Owns the data socket, the .part file and the
 * whole transfer. Returns 0 once the file is stored under its final name,
 * -1 otherwise; the caller _exit()s with it and never loops again.
 * resume_from is what the HELLO_ACK announced: blocks below it are already
 * in the .part, so the child waits for that block first. */
int session_run(int data_fd, const struct sockaddr_in *peer,
                uint32_t session_id, const uft_hello *hello,
                const char *directory, uint64_t resume_from);

#endif /* UFT_SESSION_H */
