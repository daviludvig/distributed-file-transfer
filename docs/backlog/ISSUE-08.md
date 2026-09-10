<!-- labels: area:receiver,type:feature -->
<!-- milestone: M1 — Happy path -->
<!-- depends: 05 -->
# Receiver child: DATA/ACK loop and duplicate handling

## Goal

The receiver half of stop-and-wait (PROTOCOL.md §5.2): write blocks in order,
acknowledge them, and handle duplicates correctly.

## Scope

`src/receiver/session.c`:

```c
int session_run(int data_fd, const struct sockaddr_in *peer,
                uint32_t session_id, const uft_hello *hello,
                const char *directory);
```

1. Build the `.part` path per PROTOCOL.md §7 and `open(O_RDWR | O_CREAT, 0600)`.
2. `expected = 0` for now; issue #11 seeds it from the `.meta`.
3. Loop with a `SESSION_IDLE_S` receive timeout:
   - Reject packets from a different source address or `session_id`.
   - `DATA` with `seq == expected` → `pwrite` at `seq * block_size`,
     `expected++`, `ACK seq`.
   - `DATA` with `seq == expected - 1` → `ACK seq` only. **Do not write.**
   - `DATA` with any other `seq` → ignore.
   - `FIN` → hand off to issue #09.
   - Timeout → log and exit, leaving `.part` in place for resume.

Rules that are easy to get wrong:

- Write **then** ACK, never the reverse. An ACK is a promise that the byte is
  durable enough to resume from; ACKing first turns a crash into silent
  truncation.
- Check the return of `pwrite` for a short write and retry the remainder in a
  loop. `pwrite` is allowed to write fewer bytes than requested.
- On `ENOSPC` send `ERR NO_SPACE` and exit rather than looping forever.
- Reject `seq * block_size + payload_len > file_size` — a malicious or buggy
  sender must not be able to make you write past the declared size.

## Acceptance criteria

- [ ] A 10 MB transfer produces a byte-identical `.part` (compare `sha256sum`
      of the `.part` against the source).
- [ ] Under `UFT_DROP_RATE=0.3` on the receiver's ACKs, a debug counter shows
      duplicate DATA packets arriving and shows zero duplicate `pwrite` calls.
- [ ] A DATA packet claiming `seq` beyond the file's block count is ignored and
      logged, not written.
- [ ] Two receivers' children started against the same directory with different
      files never touch each other's `.part`.
- [ ] Child exits after `SESSION_IDLE_S` with no traffic, leaving `.part` intact.

## Notes

The `expected - 1` re-ACK is the single most important line in this file. Walk
through the failure by hand before writing it: sender sends block 7, receiver
writes it and ACKs, the ACK is lost, sender's timer fires and it resends block
7. Without the re-ACK the receiver sees a "duplicate" and stays silent, the
sender retransmits `MAX_RETRIES` times and gives up — a transfer that fails
because a *success* was lost. Add a test that drops exactly one ACK to pin this.
