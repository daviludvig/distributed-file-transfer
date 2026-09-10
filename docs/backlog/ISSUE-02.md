<!-- labels: area:common,type:feature -->
<!-- milestone: M0 — Foundation -->
<!-- depends: 01 -->
# CRC-32 over a streaming interface

## Goal

One CRC-32 implementation, used for three different jobs: per-packet integrity
(PROTOCOL.md §2), file identity (§6), and end-to-end verification at FIN (§7.3).

## Scope

`src/common/crc32.h`:

```c
uint32_t crc32_init(void);
uint32_t crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t crc32_final(uint32_t crc);
uint32_t crc32_buffer(const void *data, size_t len);   /* one-shot */
```

- IEEE 802.3, reflected polynomial `0xEDB88320`, init `0xFFFFFFFF`, final XOR
  `0xFFFFFFFF`.
- 256-entry lookup table, built once at first use (or a static const table).
- Streaming, because a 1 GB file must be hashed 32 KB at a time — a one-shot
  API alone would force the whole file into memory and violate §9.

Add `crc32_file(int fd, uint64_t *size_out, uint32_t *crc_out)` in the same
module: `pread`s the file through a caller-supplied buffer of at most
`MEM_BUDGET` bytes and returns both size and CRC in one pass.

## Acceptance criteria

- [ ] `crc32_buffer("123456789", 9) == 0xCBF43926` (the standard check value).
- [ ] `crc32_buffer("", 0) == 0`.
- [ ] Streaming in 1-byte chunks, 7-byte chunks and one shot all agree on a
      1 MB random buffer.
- [ ] `crc32_file` on a 100 MB file matches `cksum`'s CRC only as a sanity
      check during development — note that `cksum` uses a *different*
      polynomial and bit order, so do not expect equality; compare against your
      own one-shot result instead.
- [ ] Unit test lives in `tests/test_crc32.c`, built by `make test`.

## Notes

The table-driven version processes one byte per iteration with a shift and an
XOR. Write it from the polynomial rather than pasting a table — the derivation
is four lines and you will be asked about it:

```c
for (uint32_t i = 0; i < 256; i++) {
    uint32_t c = i;
    for (int k = 0; k < 8; k++)
        c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
    table[i] = c;
}
```
