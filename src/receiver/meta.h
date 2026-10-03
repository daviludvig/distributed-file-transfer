#ifndef UFT_META_H
#define UFT_META_H

#include "common/protocol.h"

#include <stdint.h>

typedef struct {
    int      version;
    char     name[UFT_MAX_NAME_LEN + 1];
    uint64_t size;
    uint32_t crc32;
    uint16_t block_size;
    uint64_t blocks_committed;  /* durability watermark; see PROTOCOL.md 7.1 */
    int64_t  updated_at;
} uft_meta;

/* Build "<dir>/.<name>.<crc32hex>.part" and its ".meta" sibling. */
int meta_part_path(char *out, size_t cap, const char *dir,
                   const char *name, uint32_t crc);
int meta_meta_path(char *out, size_t cap, const char *dir,
                   const char *name, uint32_t crc);

/* Reads a sidecar written by meta_store. 0, -EINVAL if malformed, or -errno. */
int meta_load(const char *path, uft_meta *out);
/* Writes <path>.tmp, fsyncs it and renames it over <path>. 0 or -errno. */
int meta_store(const char *path, const uft_meta *m);

/* Parent-side: resume_from for HELLO_ACK. The first block both the .meta and
 * the .part vouch for, or 0 when either is missing or disagrees. */
uint64_t resume_point_for(const char *dir, const uft_hello *h);


#endif /* UFT_META_H */
