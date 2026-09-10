<!-- labels: area:receiver,type:feature -->
<!-- milestone: M1 — Happy path -->
<!-- depends: 08, 02 -->
# Completion: FIN, whole-file verification and atomic rename

## Goal

Turn a complete `.part` into a real file, and prove it is the file the sender
meant to send (PROTOCOL.md §7.3).

## Scope

On receiving `FIN`:

1. Verify `expected == total_blocks`. If not, the sender is confused — ignore
   the FIN and keep waiting for the missing block.
2. `fsync` the `.part` file descriptor.
3. `fstat` and confirm the size equals `hello->file_size`.
4. Recompute the CRC with `crc32_file()` through a 32 KB buffer.
5. Mismatch → `ERR CRC_MISMATCH`, keep the `.part`, exit non-zero.
6. Resolve the destination name: if `<dir>/<name>` already exists, try
   `<stem> (1)<ext>`, `<stem> (2)<ext>`, … up to 999, then give up with
   `ERR IO_ERROR`.
7. `rename()` `.part` → destination.
8. `unlink()` the `.meta` (a no-op until issue #10 creates it).
9. Send `FIN_ACK status=0`.
10. Stay alive for up to `SESSION_IDLE_S`, re-sending `FIN_ACK` for any further
    `FIN` that arrives, then exit 0.

Sender side: after the last block, send `FIN` and wait for `FIN_ACK` using the
same backoff as the data loop. On `FIN_ACK status != 0`, report the error and
exit non-zero. On success print a summary line with elapsed time, throughput
and retransmission count.

## Acceptance criteria

- [ ] `sha256sum` of source and destination match for a 1 byte, a 1023 byte, a
      1024 byte, a 1025 byte and a 10 MB file — the off-by-one cases around
      `block_size` are where this breaks.
- [ ] A zero-byte file produces a zero-byte destination file.
- [ ] Corrupting the `.part` on disk before FIN (`dd` one byte over it) produces
      `ERR CRC_MISMATCH` and leaves no file under the final name.
- [ ] Uploading the same file twice yields `report.pdf` and `report (1).pdf`,
      both intact.
- [ ] Step 10 works: drop the first `FIN_ACK` with `UFT_DROP_RATE` and confirm
      the sender's retransmitted FIN gets answered instead of ignored.
- [ ] No file ever appears under the final name in a partial state — verify with
      a `while true; do ls -l; done` loop during a large transfer.

## Notes

The ordering in steps 7–9 is the whole point. `rename(2)` within one filesystem
is atomic, so an observer — the web server, `ls`, the grader — sees either no
file or the complete file, never a half-written one. Writing directly to the
final name and truncating on resume would break that guarantee and would also
make the web server's `available` status a lie.

Deleting the `.meta` before sending `FIN_ACK` is deliberate: if the child dies
between the two, the file is correctly stored and the sender retries FIN, which
a later run answers. The reverse order can leave a completed file that the web
server reports as still transferring, forever.

See the footnote in PROTOCOL.md §7 about `fsync` and the assignment's ban on
invoking native commands — confirm the reading with the professor.
