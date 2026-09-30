#include "receiver/session.h"
#include "common/log.h"
#include "common/net.h"
#include "receiver/meta.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* What the handlers tell the loop */
enum {
    KEEP_GOING = 0,  /* keep the loop going */
    DONE       = 1,  /* the session is done, exit the loop */
    FAILED     = -1   /* the session failed, exit the loop */
};

/* Everything one transfer needs, so every helper takes a single ptr */
typedef struct {
    int fd; /* data socket inherited from the parent */
    const struct sockaddr_in *peer; /* the sender that issued the HELLO */
    uint32_t sid;
    const uft_hello *hello;
    const char *dir;

    uint16_t block_size;
    uint64_t total_blocks;
    uint64_t expected; /* next block needed; all below already are in disk */

    int part_fd;
    char part_path[PATH_MAX];
    char meta_path[PATH_MAX];
    uft_meta meta;

    /* The session's last word is FIN_ACK on success
    * or ERR on failure. Kept so it can be repeated if the sender never got it.
    */
    uint8_t final[UFT_MAX_DATAGRAM];
    size_t final_len;
} session_state;

/* Records n bytes already packed into s->final and sends them
*/
static void send_final(session_state *s, ssize_t n)
{
    if (n < 0) {
        LOG_ERROR("session %08x: cannot pack the final reply", s->sid);
        return;
    }
    s->final_len = (size_t)n;
    net_send(s->fd, s->peer, s->final, s->final_len);
}

/* Ends the session with ERR. Returns FAILED so callers can `return fail(...)`. */
static int fail(session_state *s, uint16_t code, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static int fail(session_state *s, uint16_t code, const char *fmt, ...)
{
    char msg[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);

    LOG_WARN("session %08x: ERR %u: %s", s->sid, code, msg);
    send_final(s, uft_pack_err(s->final, sizeof s->final, s->sid, code, msg));
    return FAILED;
}

/* Ensure the data is on disk before updating the metadata. */
static int checkpoint(session_state *s)
{
    if (fsync(s->part_fd) != 0) return -1;

    s->meta.blocks_committed = s->expected;
    s->meta.updated_at = (int64_t)time(NULL);

    int rc = meta_store(s->meta_path, &s->meta);
    if (rc != 0) {
        errno = -rc;
        return -1;
    }
    return 0;
}

static int open_part(session_state *s)
{
    const uft_hello *h = s->hello;

    if (meta_part_path(s->part_path, sizeof s->part_path, s->dir, h->name, h->file_crc32) != 0 ||
        meta_meta_path(s->meta_path, sizeof s->meta_path, s->dir, h->name, h->file_crc32) != 0)
        return fail(s, UFT_ERR_BAD_REQUEST, "file name too long for this directory");

    /* No O_TRUNC: the bytes already in a .part are what resume (#11) builds on. */
    s->part_fd = open(s->part_path, O_RDWR | O_CREAT, 0600);
    if (s->part_fd < 0) {
        int e = errno;
        return fail(s, e == ENAMETOOLONG ? UFT_ERR_BAD_REQUEST : UFT_ERR_IO,
            "cannot open the .part file: %s", strerror(e));
    }

    /* TODO(#12): flock(s->part_fd, LOCK_EX | LOCK_NB) here, before any write. */

    s->meta.version = 1;
    s->meta.size = h->file_size;
    s->meta.crc32 = h->file_crc32;
    s->meta.block_size = s->block_size;
    memcpy(s->meta.name, h->name, sizeof s->meta.name);

    if (checkpoint(s) != 0)
        return fail(s, UFT_ERR_IO, "cannot create the .meta file: %s", strerror(errno));

    return KEEP_GOING;
}

int session_run(int data_fd, const struct sockaddr_in *peer,
                uint32_t session_id, const uft_hello *hello,
                const char *directory)
{
    /* Designated initializers zero every field not named here. */
    session_state s = {
        .fd = data_fd,
        .peer = peer,
        .sid = session_id,
        .hello = hello,
        .dir = directory,
        .part_fd = -1,
        .block_size = UFT_BLOCK_SIZE,
        .expected = 0, /* TODO(#11): seed from the resume point */
    };
    s.total_blocks = (hello->file_size + s.block_size - 1) / s.block_size;

    LOG_INFO("session %08x: receiving %s, %" PRIu64 " bytes in %" PRIu64 " blocks",
             s.sid, hello->name, hello->file_size, s.total_blocks);

    int rc = open_part(&s);

    /* TODO(#18 step 7): start the DATA/ACK loop.
    * TODO (#18 step 9): FIN, verify and rename. */

    if (s.part_fd >= 0) close(s.part_fd);
    return rc == DONE ? 0 : -1;
}
