<!-- labels: area:receiver,type:feature -->
<!-- milestone: M2 — Reliability -->
<!-- depends: 09 -->
# `.meta` sidecar: durable transfer state

## Goal

Persist enough state next to every `.part` that an interrupted transfer can be
resumed by a *new process*, and that the web server can report progress without
talking to the receiver (PROTOCOL.md §7.1).

## Scope

`src/receiver/meta.h`:

```c
typedef struct {
    int      version;
    char     name[MAX_NAME_LEN + 1];
    uint64_t size;
    uint32_t crc32;
    uint16_t block_size;
    uint64_t blocks_committed;
    int64_t  updated_at;
} uft_meta;

int meta_path(char *out, size_t cap, const char *dir, const char *name, uint32_t crc);
int meta_load(const char *path, uft_meta *out);   /* -ENOENT if absent */
int meta_store(const char *path, const uft_meta *m);
```

`meta_store` must be crash-safe: write to `<path>.tmp`, `fsync`, `rename` over
`<path>`. A `.meta` truncated by a crash mid-write is worse than no `.meta` at
all — it would make the receiver resume from a garbage offset.

Wire it into the session loop:

- Create the `.meta` right after opening the `.part`, with
  `blocks_committed = 0`.
- Every `META_CHECKPOINT` (256) blocks: `fsync` the `.part`, then
  `meta_store` with the new watermark. This ordering is mandatory — the meta
  must never claim more than the data file actually holds.
- Once more on FIN, before verification.

`meta_load` must tolerate unknown keys and missing trailing newline, and must
reject a file whose `version` it does not know.

## Acceptance criteria

- [ ] `cat` of a live `.meta` during a transfer is human-readable and shows a
      `blocks_committed` that advances.
- [ ] `kill -9` the receiver child mid-transfer: the `.meta` parses cleanly and
      `blocks_committed * block_size` is less than or equal to the `.part`'s
      real size on disk, never greater. Repeat 20 times in a loop.
- [ ] A hand-corrupted `.meta` (garbage bytes, wrong version, missing key) is
      rejected and the transfer restarts from 0 rather than crashing.
- [ ] Checkpoint overhead is measured: transfer a 200 MB file with
      `META_CHECKPOINT` at 1 and at 256, and record both durations in the PR.

## Notes

The "meta never claims more than the data holds" invariant is the reason for
fsync-then-store and not the other way around. Argue it out loud once: if the
machine loses power between the two, we resume from an older point and re-send
a few blocks. If we reversed them, we would resume past data that never reached
the platter and ship a corrupted file that still passes the block count — and
only the final CRC would catch it, after a full 1 GB re-upload.

The measurement in the last acceptance criterion is not busywork. It is the
concrete number that justifies the design choice when you are asked why you did
not fsync every block.
