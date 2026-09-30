#include "receiver/meta.h"
#include "common/log.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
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

int meta_load(const char *path, uft_meta *out)
{
    (void)path; (void)out;
    return -ENOSYS;  /* TODO(#10): parse the key=value sidecar */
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

uint64_t resume_point_for(const char *dir, const uft_hello *h)
{
    (void)dir; (void)h;
    /* TODO(#11): meta_load, cross-check size/crc, clamp to the .part size. */
    return 0;
}
