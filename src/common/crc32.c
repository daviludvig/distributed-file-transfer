#include "common/crc32.h"
#include "common/protocol.h"

#include <errno.h>
#include <stdbool.h>
#include <unistd.h>

static uint32_t g_table[256];
static bool     g_ready = false;

/* Derived from the polynomial rather than pasted, so it can be explained. */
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

uint32_t crc32_init(void)
{
    if (!g_ready) build_table();
    return 0xFFFFFFFFu;
}

uint32_t crc32_update(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    if (!g_ready) build_table();
    for (size_t i = 0; i < len; i++)
        crc = g_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc;
}

uint32_t crc32_final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFu;
}

uint32_t crc32_buffer(const void *data, size_t len)
{
    return crc32_final(crc32_update(crc32_init(), data, len));
}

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
