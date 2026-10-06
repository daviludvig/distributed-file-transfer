#ifndef UFT_SESSION_H
#define UFT_SESSION_H

#include "common/protocol.h"

#include <netinet/in.h>
#include <stdint.h>

int session_run(int data_fd, const struct sockaddr_in *peer,
                uint32_t session_id, const uft_hello *hello,
                const char *directory, uint64_t resume_from);

#endif /* UFT_SESSION_H */
