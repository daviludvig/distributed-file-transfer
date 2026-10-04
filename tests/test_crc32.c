/*
 * Unit test for common/crc32.c: the standard check values, streaming in odd
 * chunk sizes against one shot, and crc32_file across its 32 kB buffer.
 * Built and run by `make unit` (and `make test`).
 */
#include "common/crc32.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures = 0;

static void check(int cond, const char *what)
{
    printf("  [%s] %s\n", cond ? "OK" : "FAIL", what);
    if (!cond) failures++;
}

/* Deterministic filler, so a failure can be reproduced exactly. */
static void fill(uint8_t *buf, size_t len, uint32_t seed)
{
    for (size_t i = 0; i < len; i++) {
        seed = seed * 1103515245u + 12345u;
        buf[i] = (uint8_t)(seed >> 16);
    }
}

static uint32_t streamed(const uint8_t *buf, size_t len, size_t chunk)
{
    uint32_t crc = crc32_init();
    for (size_t off = 0; off < len; off += chunk) {
        size_t n = len - off < chunk ? len - off : chunk;
        crc = crc32_update(crc, buf + off, n);
    }
    return crc32_final(crc);
}

/* Writes len bytes of buf to a fresh temporary file and returns its fd,
 * positioned at the start. */
static int temp_file(const uint8_t *buf, size_t len)
{
    char path[] = "/tmp/test_crc32.XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) { perror("mkstemp"); exit(2); }
    unlink(path);
    if (len > 0 && write(fd, buf, len) != (ssize_t)len) { perror("write"); exit(2); }
    lseek(fd, 0, SEEK_SET);
    return fd;
}

int main(void)
{
    printf("== check values\n");
    check(crc32_buffer("123456789", 9) == 0xCBF43926u,
          "\"123456789\" -> cbf43926 (the standard check value)");
    check(crc32_buffer("", 0) == 0, "empty input -> 0");
    const char *fox = "The quick brown fox jumps over the lazy dog";
    check(crc32_buffer(fox, strlen(fox)) == 0x414FA339u,
          "quick brown fox -> 414fa339 (same as zlib.crc32)");

    printf("== streaming agrees with one shot (1 MB)\n");
    size_t big = 1u << 20;
    uint8_t *buf = malloc(big);
    if (buf == NULL) { perror("malloc"); return 2; }
    fill(buf, big, 42);
    uint32_t whole = crc32_buffer(buf, big);
    check(streamed(buf, big, 1) == whole, "1-byte chunks");
    check(streamed(buf, big, 7) == whole, "7-byte chunks");
    check(streamed(buf, big, 32768) == whole, "32 kB chunks");
    check(streamed(buf, 0, 7) == 0, "no chunk at all -> 0");

    printf("== crc32_file\n");
    uint64_t size = 1;
    uint32_t crc = 1;
    int fd = temp_file(buf, big);
    check(crc32_file(fd, &size, &crc) == 0 && size == big && crc == whole,
          "1 MB file: size and CRC match the one-shot result");
    close(fd);

    /* 32 kB + 1 and 32 kB - 1 bytes: one byte past and short of the
     * function's internal buffer, where an off-by-one would show. */
    size_t edges[] = { 32768 + 1, 32768 - 1, 32768 };
    for (size_t i = 0; i < sizeof edges / sizeof edges[0]; i++) {
        char what[80];
        snprintf(what, sizeof what, "%zu-byte file matches crc32_buffer", edges[i]);
        fd = temp_file(buf, edges[i]);
        check(crc32_file(fd, &size, &crc) == 0 && size == edges[i] &&
              crc == crc32_buffer(buf, edges[i]), what);
        close(fd);
    }

    fd = temp_file(buf, 0);
    check(crc32_file(fd, &size, &crc) == 0 && size == 0 && crc == 0,
          "empty file -> size 0, CRC 0");
    close(fd);

    check(crc32_file(-1, &size, &crc) != 0, "bad descriptor -> error");

    free(buf);
    printf("\n passed: %s\n", failures == 0 ? "all" : "NO");
    return failures != 0;
}
