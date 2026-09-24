#ifndef UFT_CRC32_H
#define UFT_CRC32_H

#include <stddef.h>
#include <stdint.h>

/* CRC-32 (IEEE 802.3), reflected polynomial 0xEDB88320.
 * The streaming form exists because a 1 GB file must be hashed 32 kB at a
 * time; a one-shot API alone would force the file into memory. */
uint32_t crc32_init(void);
uint32_t crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t crc32_final(uint32_t crc);
uint32_t crc32_buffer(const void *data, size_t len);

/* Streams the whole file through a 32 kB buffer, returning size and CRC in
 * one pass. Returns 0, or -1 with errno set. */
int crc32_file(int fd, uint64_t *size_out, uint32_t *crc_out);

#endif /* UFT_CRC32_H */
