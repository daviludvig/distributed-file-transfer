<!-- labels: area:receiver,type:feature -->
<!-- milestone: M2 — Reliability -->
<!-- depends: 11 -->
# Concurrency safety: file locking and duplicate-HELLO deduplication

## Goal

Guarantee that two sessions can never write the same `.part`, whether they come
from two clients or from one client whose HELLO was retransmitted
(PROTOCOL.md §4.1 and §7.2).

## Scope

**Locking.** In the child, immediately after opening the `.part` and before any
`pwrite`:

```c
if (flock(part_fd, LOCK_EX | LOCK_NB) != 0)   /* EWOULDBLOCK */
    -> send ERR SESSION_BUSY, exit
```

The lock is released by the kernel when the child exits or crashes, so no
cleanup path can leak it. Do not use a lockfile; a stale lockfile after
`kill -9` would wedge the file permanently.

**Deduplication.** In the parent, a fixed-size table (16 entries, LRU by
timestamp — no dynamic allocation):

```c
struct handshake_entry {
    struct in_addr ip; uint16_t port;
    uint32_t file_crc; uint64_t file_size;
    uint32_t session_id; uint16_t data_port; uint64_t resume_from;
    time_t   at;
};
```

On HELLO, look up `(ip, port, file_crc, file_size)`:

- **Hit**, entry younger than `SESSION_IDLE_S` → resend the stored HELLO_ACK
  verbatim. Do not fork.
- **Miss or expired** → fork as usual and record the entry.

Without this, a lost HELLO_ACK makes the sender retransmit, the parent forks a
second child, and two processes fight over the same `.part`. The `flock` would
catch it — the second child would send `ERR SESSION_BUSY` and the transfer that
was merely missing an ACK would fail outright. Both mechanisms are needed: the
table for correctness of the common case, the lock for everything else.

## Acceptance criteria

- [ ] Two senders, same file, same time, from different hosts: one completes,
      the other gets `ERR SESSION_BUSY` and exits non-zero with a clear message.
- [ ] Two senders, *different* files, same time: both complete, both hashes
      match, and `ps --forest` shows two children.
- [ ] Five concurrent senders with five different 100 MB files all complete
      byte-identically.
- [ ] `UFT_DROP_RATE=0.5` on the receiver (so HELLO_ACKs are lost): exactly one
      child is forked per transfer. Assert on the fork count in the log, not on
      the outcome.
- [ ] `kill -9` a child mid-transfer and immediately restart the same sender:
      the new session acquires the lock (the dead child's was released) and
      resumes.

## Notes

`flock` is advisory and per open-file-description. Two `open()` calls in the
same process get independent locks; a `dup`/`fork` shares one. That is exactly
the semantics we want here, but read `flock(2)` before relying on it, and note
that it does not work across NFS — fine for this assignment, worth a sentence
in the README.

This issue is the source material for report question 2. Record the terminal
sessions and `ps --forest` output while running the acceptance tests.
