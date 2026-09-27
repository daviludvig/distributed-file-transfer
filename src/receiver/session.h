#ifndef UFT_SESSION_H
#define UFT_SESSION_H

#include "common/protocol.h"

#include <netinet/in.h>
#include <stdint.h>

/* Runs in the forked child. Owns the data socket, the .part file and the
 * whole transfer. Never returns to the caller's loop: the child exits here. */
int session_run(int data_fd, const struct sockaddr_in *peer,
                uint32_t session_id, const uft_hello *hello,
                const char *directory);

#endif /* UFT_SESSION_H */
