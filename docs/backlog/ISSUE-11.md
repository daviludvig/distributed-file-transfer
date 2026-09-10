<!-- labels: area:receiver,area:sender,type:feature -->
<!-- milestone: M2 — Reliability -->
<!-- depends: 10 -->
# Resume: negotiate the restart point after a client interruption

## Goal

Deliver the assignment's headline requirement: a killed sender restarts and the
transfer continues from where it stopped, with no duplicated or corrupted bytes
on the server (PROTOCOL.md §6).

## Scope

Receiver, in the control loop (replacing the `TODO(#11)` from issue #05):

1. Compute the `.part`/`.meta` paths from `hello->name` and `hello->file_crc32`.
2. `meta_load`. On `-ENOENT` → `resume_from = 0`.
3. On success, cross-check `size`, `crc32` and `block_size` against the HELLO.
   Any mismatch → treat as a fresh transfer and overwrite (the crc32 is in the
   filename, so a genuinely different file gets a different `.part`).
4. Also `stat` the `.part`: if it is shorter than
   `blocks_committed * block_size`, trust the shorter value. Disk truth beats
   metadata.
5. Put the result in `HELLO_ACK.resume_from`, and seed the child's `expected`
   with the same number.

Sender: already receives `resume_from` from issue #06 and starts its loop
there. Add the edge cases:

- `resume_from == total_blocks` → skip the data loop entirely, send FIN.
- `resume_from > total_blocks` → the server is confused; abort with a clear
  error rather than reading past EOF.

Also handle the case where the *destination file already exists complete*: the
receiver finds `<dir>/<name>` with a matching size and CRC and no `.part`. It
may answer `resume_from = total_blocks` so the sender finishes instantly. Treat
this as optional polish, but if you skip it, say so in the README.

## Acceptance criteria

- [ ] Transfer a 500 MB file, `kill -9` the sender at roughly 30%, restart the
      identical command: it reports a non-zero resume point, completes, and
      `sha256sum` matches the source.
- [ ] Repeat the kill three times during one file. Still byte-identical.
- [ ] The receiver's `.part` is never truncated or rewritten from zero across
      a resume — verify by watching its size with `stat` across the restart.
- [ ] Resuming with a *different* file of the same name creates a second
      `.part` and both complete correctly.
- [ ] After a resume, the total bytes written by the receiver (debug counter)
      is at most `file_size + META_CHECKPOINT * block_size` — proving that
      re-sent blocks are bounded by the checkpoint interval, not unbounded.

## Notes

Step 4 is the belt-and-braces check that makes the checkpointing scheme in #10
safe. Metadata and data are two files; any scheme that trusts one without
consulting the other has a window where they disagree.

This issue produces the diagram for report question 1. Capture the actual
terminal output of the kill-and-resume run while you have it — reconstructing
it the night before the report is due is miserable.
