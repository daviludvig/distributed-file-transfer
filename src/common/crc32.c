#include "common/crc32.h"
#include "common/protocol.h"

#include <errno.h>
#include <stdbool.h>
#include <unistd.h>

static uint32_t g_table[256];
static bool     g_ready = false;

/* Derived from the polynomial rather than pasted, so it can be explained. 
 * Builds the CRC32 lookup table for efficient computation of the checksum.
 * Instead of calculating the CRC32 checksum bit by bit, we precompute the results
 * for all possible byte values (0-255) and store them in a lookup table. This allows
 * us to compute the CRC32 checksum of a data stream byte by byte using the precomputed 
 * values, which is much faster than calculating it from scratch for each byte.
 * 
 * The polynomial is x^32 + x^26 + x^23 + x^22 + x^16 + x^12 + x^11 + x^10 +
 * x^8 + x^7 + x^5 + x^4 + x^2 + x + 1, which is 0x04C11DB7. The reflected
 * version is 0xEDB88320, which is what we use here.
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
 * The initial value is set to 0xFFFFFFFF, which is the standard starting value for CRC32.
 * This function ensures that the lookup table is built before any CRC32 computation begins.
 * 
 * @return The initial CRC32 value (0xFFFFFFFF).
*/
uint32_t crc32_init(void)
{
    if (!g_ready) build_table();
    return 0xFFFFFFFFu;
}

/* Updates the CRC32 value with the given data.
 * This function processes the input data byte by byte, updating the CRC32 value
 * using the precomputed lookup table.
 * 
 * @param crc The current CRC32 value.
 * @param data A pointer to the data to be processed.
 * @param len The length of the data in bytes.
 * @return The updated CRC32 value.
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
 * 
 * @param crc The current CRC32 value.
 * @return The final CRC32 value.
*/
uint32_t crc32_final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFu;
}

/* Computes the CRC32 checksum of a buffer of data.
 * This function initializes the CRC32 computation, updates it with the data,
 * and finalizes it to produce the final checksum.
 * 
 * @param data A pointer to the data to be checksummed.
 * @param len The length of the data in bytes.
 * @return The CRC32 checksum of the data.
*/
uint32_t crc32_buffer(const void *data, size_t len)
{
    return crc32_final(crc32_update(crc32_init(), data, len));
}

/* Computes the CRC32 checksum of a file.
 * This function reads the file in chunks and computes the CRC32 checksum
 * of the entire file. This is useful for verifying the integrity of files 
 * after transfer or storage, because not only does the CRC32 checksum for 
 * each packet get verified, but the entire file's checksum is also computed 
 * and can be compared to the expected value.
 * 
 * @param fd The file descriptor of the file to be checksummed.
 * @param size_out A pointer to a variable where the file size will be stored.
 * @param crc_out A pointer to a variable where the CRC32 checksum will be stored.
 * @return 0 on success, or a negative error code on failure.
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
