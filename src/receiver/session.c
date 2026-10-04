#include "receiver/session.h"
#include "common/crc32.h"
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
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* A superseded child dies within milliseconds of its SIGTERM; 10 x 50 ms is
 * plenty, and short enough that a real conflict is answered at once. */
#define LOCK_TRIES   10
#define LOCK_WAIT_MS 50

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

    uint64_t blocks_written; /* debug counters */
    uint64_t duplicates;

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

    /* One session per .part, taken before any write. The
     * kernel drops the lock when this process exits, however it exits, so no
     * path can leak it. A child superseded a moment ago (control.c) may still
     * be dying: give it a few short tries before calling the file busy. */
    for (int tries = 1; flock(s->part_fd, LOCK_EX | LOCK_NB) != 0; tries++) {
        if (errno != EWOULDBLOCK)
            return fail(s, UFT_ERR_IO, "cannot lock the .part file: %s", strerror(errno));
        if (tries == LOCK_TRIES)
            return fail(s, UFT_ERR_SESSION_BUSY, "another session is writing this file");
        nanosleep(&(struct timespec){ .tv_nsec = LOCK_WAIT_MS * 1000000L }, NULL);
    }

    s->meta.version = 1;
    s->meta.size = h->file_size;
    s->meta.crc32 = h->file_crc32;
    s->meta.block_size = s->block_size;
    memcpy(s->meta.name, h->name, sizeof s->meta.name);

    if (checkpoint(s) != 0)
        return fail(s, UFT_ERR_IO, "cannot create the .meta file: %s", strerror(errno));

    return KEEP_GOING;
}

// static uint64_t now_ms(void)
// {
//     struct timespec ts;
//     clock_gettime(CLOCK_MONOTONIC, &ts);
//     return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000u;
// }

/*
 * Waits until `deadline` for a datagram that belongs to this session.
 *
 * Everything else -- another peer, a failed CRC, a stale session_id -- is
 * dropped here and does NOT move the deadline. SO_RCVTIMEO restarts on every
 * recvfrom, so relying on it alone would let a trickle of junk keep the child
 * alive forever. Returns 1 with *p filled, 0 when the deadline passes, -1 on
 * error.
 */
static int recv_valid(session_state *s, uint8_t *buf, size_t cap,
                      uint64_t deadline, uft_packet *p)
{
    for (;;) {
        uint64_t now = now_ms();
        if (now >= deadline) return 0;
        if (net_set_rcv_timeout(s->fd, (unsigned)(deadline - now)) != 0) return -1;

        struct sockaddr_in from;
        ssize_t n = net_recv(s->fd, &from, buf, cap);
        if (n == 0) continue; /* timeout, the check above will catch it next loop */
        if (n < 0) return -1;

        if (!net_same_peer(&from, s->peer)) continue;

        int rc = uft_unpack(buf, (size_t)n, p);
        if (rc != 0) {
            LOG_DEBUG("session %08x: dropping %zd-byte datagram from peer (code %d)",
                      s->sid, n, rc);
            continue;
        }

        if (p->session_id != s->sid) {
            LOG_DEBUG("session %08x: dropping %zd-byte datagram from peer: wrong session ID %08x",
                      s->sid, n, p->session_id);
            continue;
        }
        return 1;
    }
}

static void send_ack(session_state *s, uint64_t seq)
{
    uint8_t out[UFT_HEADER_SIZE]; /* 20 bytes */
    uft_packet p = {
        .type = UFT_ACK,
        .session_id = s->sid,
        .seq = seq,
    };

    ssize_t n = uft_pack(&p, out, sizeof out);
    if (n > 0) net_send(s->fd, s->peer, out, (size_t)n);
}

/* pwrite may not write all bytes in one call, so it's necessary to loop until all bytes are written. */
static int write_all(int fd, const uint8_t *buf, size_t len, off_t off)
{
    while (len > 0) {
        ssize_t n = pwrite(fd, buf, len, off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        buf += n;
        len -= (size_t)n;
        off += (off_t)n;
    }
    return 0;
}

static int on_data(session_state *s, const uft_packet *p)
{
    if (p->seq == s->expected && s->expected < s->total_blocks) {
        uint64_t off = p->seq * s->block_size;
        uint64_t want = s->hello->file_size - off;
        if (want > s->block_size) want = s->block_size;

        /* Every block is exactly block_size except the last. A wrong length
         * that passed the CRC is a sender bug, not noise: say so now instead
         * of letting the sender retry the same mistake ten times. */
        if (p->payload_len != want)
            return fail(s, UFT_ERR_BAD_REQUEST,
                "block %" PRIu64 " has %u bytes, expected %" PRIu64,
                p->seq, p->payload_len, want);

        if (write_all(s->part_fd, p->payload, p->payload_len, (off_t)off) != 0) {
            int e = errno;
            return fail(s, e == ENOSPC ? UFT_ERR_NO_SPACE : UFT_ERR_IO,
                "cannot write block %" PRIu64 ": %s", p->seq, strerror(e));
        }

        /* Write, then ACK. An ACK promises the block is on disk. */
        s->expected++;
        s->blocks_written++;

        /* Every UFT_META_CHECKPOINT blocks, make the progress durable so a
        * resume can start near here instead of at block 0.
        */
        if (s->expected % UFT_META_CHECKPOINT == 0 && checkpoint(s) != 0) {
            int e = errno;
            return fail(s, UFT_ERR_IO, "cannot checkpoint at block %" PRIu64 ": %s",
                        s->expected, strerror(e));
        }

        send_ack(s, p->seq);
        LOG_DEBUG("session %08x: block %" PRIu64 "/%" PRIu64 " written, ACK sent",
                  s->sid, p->seq, s->total_blocks);
        return KEEP_GOING;
    }

    /* Our ACK for the previous block was lost and the sender retransmitted it.
     * The block is already on disk: confirm again, do NOT write it again.
     * Without this, the sender retries until it gives up -- a transfer that
     * fails because a success was lost. */
    if (s->expected > 0 && p->seq == s->expected - 1) {
        s->duplicates++;
        send_ack(s, p->seq);
        return KEEP_GOING;
    }

    LOG_DEBUG("session %08x: ignoring DATA %" PRIu64 " (expected %" PRIu64 ")",
              s->sid, p->seq, s->expected);
    return KEEP_GOING;
}

/* "name (999).ext" is the last name tried; past it the directory is full of
 * copies of the same name, and the upload fails instead of looping on. */
#define MAX_NAME_SUFFIX 999

/*
 * Publishes the verified .part under its final name without ever replacing
 * an existing file: "report.pdf", else "report (1).pdf", "report (2).pdf"...
 *
 * link(2) creates the new name or fails with EEXIST; unlike rename(2), it
 * never overwrites. Checking whether a name is free and taking it is that one
 * call, so two sessions finishing at the same moment cannot both pick the same
 * free name. Like rename, it is atomic: an observer sees no file or the whole
 * file. Returns 0 with dest filled, or -1 with errno set.
 */
static int publish_part(session_state *s, char *dest, size_t cap)
{
    const char *name = s->hello->name;

    /* The suffix goes before the last dot, unless that dot starts the name:
     * ".bashrc" has no extension and becomes ".bashrc (1)". */
    const char *ext = strrchr(name, '.');
    if (ext == NULL || ext == name) ext = name + strlen(name);
    int stem = (int)(ext - name);

    for (int i = 0; i <= MAX_NAME_SUFFIX; i++) {
        int n = (i == 0)
            ? snprintf(dest, cap, "%s/%s", s->dir, name)
            : snprintf(dest, cap, "%s/%.*s (%d)%s", s->dir, stem, name, i, ext);
        if (n < 0 || (size_t)n >= cap) {
            errno = ENAMETOOLONG;
            return -1;
        }

        if (link(s->part_path, dest) == 0) {
            /* The data now lives under dest; the .part name is just a leftover. */
            if (unlink(s->part_path) != 0)
                LOG_WARN("session %08x: cannot remove %s: %s",
                         s->sid, s->part_path, strerror(errno));
            return 0;
        }
        if (errno != EEXIST) return -1;
    }
    errno = EEXIST;
    return -1;
}

/* Any failure ends in ERR and keeps the .part. */
static int finish(session_state *s)
{
    if (checkpoint(s) != 0)
        return fail(s, UFT_ERR_IO, "cannot sync before verifying: %s", strerror(errno));

    struct stat st;
    if (fstat(s->part_fd, &st) != 0)
        return fail(s, UFT_ERR_IO, "cannot stat .part: %s", strerror(errno));
    if ((uint64_t)st.st_size != s->hello->file_size)
        return fail(s, UFT_ERR_CRC_MISMATCH,
                    "size on disk is %lld, HELLO said %" PRIu64,
                    (long long)st.st_size, s->hello->file_size);

    uint64_t size;
    uint32_t crc;
    if (crc32_file(s->part_fd, &size, &crc) != 0)
        return fail(s, UFT_ERR_IO, "cannot read back the .part file: %s", strerror(errno));
    if (crc != s->hello->file_crc32)
        return fail(s, UFT_ERR_CRC_MISMATCH,
                    "file crc32 is %08x, HELLO said %08x", crc, s->hello->file_crc32);

    char dest[PATH_MAX];
    if (publish_part(s, dest, sizeof dest) != 0)
        return fail(s, UFT_ERR_IO, "cannot publish the file: %s", strerror(errno));

    /* Before FIN_ACK: if we die between the two, the file is stored and
    the web server does not report it as transferring forever */
    if (unlink(s->meta_path) != 0)
        LOG_WARN("session %08x: cannot remove %s: %s", s->sid, s->meta_path, strerror(errno));

    /* Failures travel as ERR, so a v1 FIN_ACK always says 0 */
    uint8_t status[2] = {0, 0};
    uft_packet p = {
        .type = UFT_FIN_ACK,
        .payload_len = sizeof status,
        .session_id = s->sid,
        .seq = s->total_blocks,
        .payload = status,
    };
    send_final(s, uft_pack(&p, s->final, sizeof s->final));

    LOG_INFO("session %08x: stored %s, %" PRIu64 " bytes, crc32=%08x in %" PRIu64 " blocks",
             s->sid, dest, size, crc, s->total_blocks);
    return DONE;
}

static int on_fin(session_state *s, const uft_packet *p)
{
    /* A FIN before the last block, or with a different block count, means
     * the sender is confused. Keep waiting for the blocks we still need. */
    if (p->seq != s->total_blocks || s->expected != s->total_blocks) {
        LOG_WARN("session %08x: ignoring FIN %" PRIu64 " at block %" PRIu64 "/%" PRIu64,
                 s->sid, p->seq, s->expected, s->total_blocks);
        return KEEP_GOING;
    }
    return finish(s);
}

/* Stop and wait, receiver side */
static int transfer(session_state *s)
{
    uint8_t buf[UFT_MAX_DATAGRAM];
    uft_packet p;

    for (;;) {
        uint64_t deadline = now_ms() + UFT_SESSION_IDLE_S * 1000ULL;

        int got = recv_valid(s, buf, sizeof buf, deadline, &p);
        if (got < 0) return FAILED;
        if (got == 0) {
            LOG_WARN("session %08x: idle for %ds at block %" PRIu64 "/%" PRIu64
                     ", keeping the .part for resume",
                     s->sid, UFT_SESSION_IDLE_S, s->expected, s->total_blocks);
            return FAILED;
        }

        int rc;
        switch (p.type) {
            case UFT_DATA: rc = on_data(s, &p); break;
            case UFT_FIN:  rc = on_fin(s, &p);  break;
            default:
                LOG_DEBUG("session %08x: ignoring %s", s->sid, uft_type_name(p.type));
                rc = KEEP_GOING;
        }
        if (rc != KEEP_GOING) return rc;
    }
}

/*
 * FIN_ACK and ERR can be lost like any datagram. Instead of retransmitting
 * blindly, stay reachable and answer every further packet from the sender
 * with the same final reply.
 *
 * The sender retransmits at least every UFT_RTO_MAX_MS while it still waits,
 * so twice that in silence means it either got the reply or gave up. Waiting
 * the full SESSION_IDLE_S would pin a finished child for a minute, and
 * MAX_SESSIONS (#13) counts lingering children like active ones.
 */
static void linger(session_state *s)
{
    uint8_t buf[UFT_MAX_DATAGRAM];
    uft_packet p;

    for (;;) {
        uint64_t deadline = now_ms() + UFT_RTO_MAX_MS * 2ULL;
        if (recv_valid(s, buf, sizeof buf, deadline, &p) != 1) return;

        LOG_DEBUG("session %08x: repeating the final reply for a late %s",
                  s->sid, uft_type_name(p.type));
        net_send(s->fd, s->peer, s->final, s->final_len);
    }
}

int session_run(int data_fd, const struct sockaddr_in *peer,
                uint32_t session_id, const uft_hello *hello,
                const char *directory, uint64_t resume_from)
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
        .expected = resume_from,
    };
    s.total_blocks = (hello->file_size + s.block_size - 1) / s.block_size;

    LOG_INFO("session %08x: receiving %s, %" PRIu64 " bytes in %" PRIu64
            " blocks, starting at block %" PRIu64,
            s.sid, hello->name, hello->file_size, s.total_blocks, s.expected);

    int rc = open_part(&s);
    if (rc == KEEP_GOING) rc = transfer(&s);

    LOG_INFO("session %08x: %" PRIu64 " blocks written, %" PRIu64
             " retransmitted blocks re-acknowledged without writing",
             s.sid, s.blocks_written, s.duplicates);

    if (s.final_len > 0) linger(&s);
    if (s.part_fd >= 0) close(s.part_fd);

    return rc == DONE ? 0 : -1;
}
