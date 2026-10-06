#include "common/crc32.h"
#include "common/protocol.h"

#include <errno.h>
#include <stdbool.h>
#include <unistd.h>

static uint32_t g_table[256];
static bool     g_ready = false;

/* Derived from the polynomial rather than pasted, so it can be explained. 
 * Builds the CRC32 lookup table for efficient computation of the checksum.
*/
static void build_table(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        g_table[i] = c;
    }
    g_ready = true;
}

/* Initializes the CRC32 computation by returning the initial CRC value.
*/
uint32_t crc32_init(void)
{
    if (!g_ready) build_table();
    return 0xFFFFFFFFu;
}

/* Updates the CRC32 value with the given data.
*/
uint32_t crc32_update(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    if (!g_ready) build_table();
    for (size_t i = 0; i < len; i++)
        crc = g_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc;
}

/* Finalizes the CRC32 computation by XORing the final CRC value with 0xFFFFFFFF.
 * This is the standard way to finalize a CRC32 computation.
*/
uint32_t crc32_final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFu;
}

/* Computes the CRC32 checksum of a buffer of data.
*/
uint32_t crc32_buffer(const void *data, size_t len)
{
    return crc32_final(crc32_update(crc32_init(), data, len));
}

/* Computes the CRC32 checksum of a file.
*/
int crc32_file(int fd, uint64_t *size_out, uint32_t *crc_out)
{
    uint8_t  buf[UFT_MEM_BUDGET];
    uint32_t crc   = crc32_init();
    uint64_t total = 0;
    off_t    off   = 0;

    for (;;) {
        ssize_t n = pread(fd, buf, sizeof buf, off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) break;
        crc    = crc32_update(crc, buf, (size_t)n);
        total += (uint64_t)n;
        off   += n;
    }

    *size_out = total;
    *crc_out  = crc32_final(crc);
    return 0;
}
