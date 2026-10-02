/*
 * Unit test for receiver/meta.c: meta_store and meta_load round-trip, and
 * meta_load rejects what it must. Build and run:
 *
 *   gcc -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE -Isrc \
 *       tests/test_meta.c src/receiver/meta.c src/common/log.c -o build/test_meta
 *   ./build/test_meta
 */
#include "receiver/meta.h"

#include <errno.h>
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

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f == NULL) { perror(path); exit(2); }
    fputs(text, f);
    fclose(f);
}

int main(void)
{
    char dir[] = "/tmp/test_meta.XXXXXX";
    if (mkdtemp(dir) == NULL) { perror("mkdtemp"); return 2; }
    char path[256];
    snprintf(path, sizeof path, "%s/x.meta", dir);

    uft_meta in = {
        .version = 1, .name = "a=b.txt", .size = 614400, .crc32 = 0x3aa4ee23,
        .block_size = 1024, .blocks_committed = 512, .updated_at = 1790906100
    };
    uft_meta out;
    check(meta_store(path, &in) == 0, "meta_store writes the sidecar");
    check(meta_load(path, &out) == 0, "meta_load reads it back");
    check(out.version == 1 && strcmp(out.name, "a=b.txt") == 0 &&
          out.size == 614400 && out.crc32 == 0x3aa4ee23 &&
          out.block_size == 1024 && out.blocks_committed == 512 &&
          out.updated_at == 1790906100,
          "every field survives the round trip, '=' inside the name included");

    const char *base = "version=1\nname=x\nsize=3\ncrc32=0000abcd\n"
                       "block_size=1024\nblocks_committed=0\nupdated_at=1";
    write_text(path, base);
    check(meta_load(path, &out) == 0, "missing trailing newline is accepted");

    char buf[512];
    snprintf(buf, sizeof buf, "%s\nfuture=1\n", base);
    write_text(path, buf);
    check(meta_load(path, &out) == 0, "unknown key is ignored");

    const struct { const char *text, *what; } bad[] = {
        { "version=1\nname=x\nsize=3\ncrc32=0000abcd\nblock_size=1024\nblocks_committed=0\n",
          "missing updated_at -> rejected" },
        { "version=2\nname=x\nsize=3\ncrc32=0000abcd\nblock_size=1024\nblocks_committed=0\nupdated_at=1\n",
          "version 2 -> rejected" },
        { "version=1\nname=x\nsize=-3\ncrc32=0000abcd\nblock_size=1024\nblocks_committed=0\nupdated_at=1\n",
          "negative size -> rejected" },
        { "version=1\nname=x\nsize=3\ncrc32=zz\nblock_size=1024\nblocks_committed=0\nupdated_at=1\n",
          "non-hex crc32 -> rejected" },
        { "version=1\nname=x\nsize=3\ncrc32=0000abcd\nblock_size=0\nblocks_committed=0\nupdated_at=1\n",
          "block_size 0 -> rejected" },
        { "", "empty file -> rejected" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        write_text(path, bad[i].text);
        out.size = 4242;
        check(meta_load(path, &out) == -EINVAL && out.size == 4242, bad[i].what);
    }

    unlink(path);
    check(meta_load(path, &out) == -ENOENT, "absent file -> -ENOENT");

    rmdir(dir);
    printf("\n passed: %s\n", failures == 0 ? "all" : "NO");
    return failures != 0;
}
