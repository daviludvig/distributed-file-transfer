#include "receiver/meta.h"
#include "common/log.h"

#include <errno.h>
#include <stdio.h>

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

int meta_store(const char *path, const uft_meta *m)
{
    (void)path; (void)m;
    return -ENOSYS;  /* TODO(#10): write .tmp, fsync, rename */
}

uint64_t resume_point_for(const char *dir, const uft_hello *h)
{
    (void)dir; (void)h;
    /* TODO(#11): meta_load, cross-check size/crc, clamp to the .part size. */
    return 0;
}
