#include "receiver/session.h"
#include "common/log.h"
#include "common/net.h"

#include <inttypes.h>

int session_run(int data_fd, const struct sockaddr_in *peer,
                uint32_t session_id, const uft_hello *hello,
                const char *directory)
{
    (void)data_fd; (void)peer; (void)directory;

    /* TODO(#18 step 7): open the .part, then the DATA/ACK loop.
     * TODO(#8): duplicate detection. TODO(#9): FIN and rename. */
    LOG_WARN("session %08x for %s: transfer not implemented yet",
             session_id, hello->name);
    return -1;
}
