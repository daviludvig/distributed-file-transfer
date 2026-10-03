#include "receiver/meta.h"
#include "common/log.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int meta_part_path(char *out, size_t cap, const char *dir,
                   const char *name, uint32_t crc)
{
    int n = snprintf(out, cap, "%s/.%s.%08x.part", dir, name, crc);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

int meta_meta_path(char *out, size_t cap, const char *dir,
                   const char *name, uint32_t crc)
{
    int n = snprintf(out, cap, "%s/.%s.%08x.meta", dir, name, crc);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

/* Unsigned decimal or hex number that must fill the whole string. strtoull
 * alone accepts a leading '-', '+' or spaces, so the first character is
 * checked by hand. */
static int parse_num(const char *v, int base, uint64_t *out)
{
    if (!(base == 16 ? isxdigit((unsigned char)v[0]) : isdigit((unsigned char)v[0])))
        return -1;
    char *end;
    errno = 0;
    unsigned long long x = strtoull(v, &end, base);
    if (errno != 0 || *end != '\0') return -1;
    *out = x;
    return 0;
}

/* The mirror of meta_store and of the web server's readMeta: one key=value
 * per line, split on the first '=' because a name may contain '='. Unknown
 * keys are ignored; a missing key, a bad value or another version is
 * -EINVAL. *out is only written on success. Returns 0 or -errno. */
int meta_load(const char *path, uft_meta *out)
{
    char buf[1024];  /* meta_store writes well under 512 bytes */
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;

    size_t len = 0;
    for (;;) {
        ssize_t n = read(fd, buf + len, sizeof buf - 1 - len);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { int e = errno; close(fd); return -e; }
        if (n == 0) break;
        len += (size_t)n;
        if (len == sizeof buf - 1) { close(fd); return -EINVAL; }
    }
    close(fd);
    buf[len] = '\0';

    enum { K_VERSION = 1, K_NAME = 2, K_SIZE = 4, K_CRC = 8, K_BLOCK = 16,
           K_COMMITTED = 32, K_UPDATED = 64, K_ALL = 127 };
    uft_meta m;
    memset(&m, 0, sizeof m);
    unsigned seen = 0;

    for (char *line = buf; *line != '\0'; ) {
        char *nl = strchr(line, '\n');
        if (nl != NULL) *nl = '\0';

        char *eq = strchr(line, '=');
        if (eq != NULL) {
            *eq = '\0';
            const char *k = line, *v = eq + 1;
            uint64_t x = 0;
            int bad = 0;

            if (strcmp(k, "version") == 0) {
                bad = parse_num(v, 10, &x) != 0 || x != 1;
                m.version = 1; seen |= K_VERSION;
            } else if (strcmp(k, "name") == 0) {
                size_t n = strlen(v);
                bad = n == 0 || n > UFT_MAX_NAME_LEN;
                if (!bad) memcpy(m.name, v, n + 1);
                seen |= K_NAME;
            } else if (strcmp(k, "size") == 0) {
                bad = parse_num(v, 10, &m.size) != 0;
                seen |= K_SIZE;
            } else if (strcmp(k, "crc32") == 0) {
                bad = parse_num(v, 16, &x) != 0 || x > UINT32_MAX;
                m.crc32 = (uint32_t)x; seen |= K_CRC;
            } else if (strcmp(k, "block_size") == 0) {
                bad = parse_num(v, 10, &x) != 0 || x == 0 || x > UINT16_MAX;
                m.block_size = (uint16_t)x; seen |= K_BLOCK;
            } else if (strcmp(k, "blocks_committed") == 0) {
                bad = parse_num(v, 10, &m.blocks_committed) != 0;
                seen |= K_COMMITTED;
            } else if (strcmp(k, "updated_at") == 0) {
                bad = parse_num(v, 10, &x) != 0 || x > INT64_MAX;
                m.updated_at = (int64_t)x; seen |= K_UPDATED;
            }
            if (bad) return -EINVAL;
        }

        if (nl == NULL) break;
        line = nl + 1;
    }

    if (seen != K_ALL) return -EINVAL;
    *out = m;
    return 0;
}

/* Crash-safe by construction: the text goes to "<path>.tmp", is fsync'd,
 * and only then renamed over <path>. rename(2) is atomic, so a reader -- our
 * own meta_load or the Go web server -- sees the old sidecar or the new one,
 * never a half-written one that would resume from a garbage offset. */
int meta_store(const char *path, const uft_meta *m)
{
    char tmp[PATH_MAX];
    int n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n < 0 || (size_t)n >= sizeof tmp) return -ENAMETOOLONG;

    char text[512];
    int len = snprintf(text, sizeof text,
        "version=%d\n"
        "name=%s\n"
        "size=%" PRIu64 "\n"
        "crc32=%08x\n"
        "block_size=%u\n"
        "blocks_committed=%" PRIu64 "\n"
        "updated_at=%" PRId64 "\n",
        m->version, m->name, m->size, m->crc32,
        (unsigned)m->block_size, m->blocks_committed,
        m->updated_at);

    if (len < 0 || (size_t)len >= sizeof text) return -EOVERFLOW;

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -errno;

    int err = 0;
    for (size_t off = 0; off < (size_t)len && err == 0; ) {
        ssize_t w = write(fd, text + off, (size_t)len - off);
        if (w >= 0) off += (size_t)w;
        else if (errno != EINTR) err = errno;
    }
    if (err == 0 && fsync(fd) != 0) err = errno;
    if (close(fd) != 0 && err == 0) err = errno;
    if (err == 0 && rename(tmp, path) != 0) err = errno;

    if (err != 0) {
        unlink(tmp);
        return -err;
    }

    return 0;
}

/*
 * Where a returning sender may restart: the first block that
 * both the .meta and the .part vouch for. Anything doubtful answers 0, which
 * costs time but never correctness -- the child rewrites blocks in place.
 */
uint64_t resume_point_for(const char *dir, const uft_hello *h)
{
    char part[PATH_MAX], meta[PATH_MAX];
    if (meta_part_path(part, sizeof part, dir, h->name, h->file_crc32) != 0 ||
        meta_meta_path(meta, sizeof meta, dir, h->name, h->file_crc32) != 0)
        return 0;

    uft_meta m;
    int rc = meta_load(meta, &m);
    if (rc != 0) {
        if (rc != -ENOENT)
            LOG_WARN("ignoring %s: %s", meta,
                     rc == -EINVAL ? "malformed" : strerror(-rc));
        return 0;
    }

    /* The path already encodes name and crc32, so a disagreement here means
     * the sidecar was edited by hand or comes from another receiver build. */
    uint64_t total = (h->file_size + UFT_BLOCK_SIZE - 1) / UFT_BLOCK_SIZE;
    if (strcmp(m.name, h->name) != 0 || 
        m.size != h->file_size ||
        m.crc32 != h->file_crc32 || 
        m.block_size != UFT_BLOCK_SIZE ||
        m.blocks_committed > total) {
        LOG_WARN("ignoring %s: it does not match this HELLO", meta);
        return 0;
    }

    /* Disk truth beats metadata. The .meta only promises; the .part holds the
     * bytes. Never resume past a block the .part is too short to contain. */
    struct stat st;
    if (stat(part, &st) != 0) return 0;
    uint64_t on_disk = (uint64_t)st.st_size >= h->file_size
                     ? total
                     : (uint64_t)st.st_size / UFT_BLOCK_SIZE;

    return m.blocks_committed < on_disk ? m.blocks_committed : on_disk;
}
