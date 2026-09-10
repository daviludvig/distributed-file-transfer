<!-- labels: area:sender,type:feature -->
<!-- milestone: M1 — Happy path -->
<!-- depends: 06 -->
# Sender: stop-and-wait transmission loop

## Goal

The core of the assignment. Implement the sender half of stop-and-wait ARQ
exactly as specified in PROTOCOL.md §5.1, including retransmission and
exponential backoff.

## Scope

```c
int sender_run(int fd, const struct sockaddr_in *peer, int file_fd,
               uint32_t session_id, uint64_t file_size,
               uint16_t block_size, uint64_t resume_from);
```

Loop invariant: at most one unacknowledged DATA packet exists at any time.

- Read block `n` with `pread(file_fd, buf, len, n * block_size)`. Never
  `lseek` + `read`: `pread` makes the offset explicit at the call site, which is
  what a reviewer needs to see, and it does not carry hidden state between
  retransmissions.
- The last block is `file_size - n * block_size` bytes, which may be less than
  `block_size` and is never zero (a zero-byte file is handled before the loop).
- On `ACK` with `seq == n`: advance, reset `rto` to `RTO_INITIAL_MS`, reset the
  retry counter.
- On `ACK` with `seq < n`: a delayed duplicate. Ignore it and keep waiting on
  the *same* deadline — do not restart the timer, or a stream of stale ACKs can
  stall the transfer indefinitely.
- On `ERR`: abort, print the code, exit non-zero.
- On timeout: retransmit the identical datagram, `rto = min(rto * 2,
  RTO_MAX_MS)`, `tries++`. At `MAX_RETRIES` abort with a message that says the
  partial upload is resumable.
- Ignore any packet whose `session_id` differs or whose source is not the peer.

Progress reporting: a single rewritten line (`\r`) at most 10 times per second,
showing percentage, MB/s and retransmission count. Suppress it when stdout is
not a TTY so logs stay parseable.

## Acceptance criteria

- [ ] A 10 MB file transfers byte-identically (`sha256sum` on both sides) with
      no loss injection.
- [ ] `UFT_DROP_RATE=0.3` on the sender: transfer completes, output identical,
      retransmission counter greater than zero.
- [ ] `UFT_DROP_RATE=0.3` on the *receiver* (dropping ACKs): transfer still
      completes, and the receiver writes each block exactly once — assert via
      the receiver's debug log, not just the final hash.
- [ ] `UFT_CORRUPT_RATE=0.1`: transfer completes, output identical.
- [ ] `valgrind --leak-check=full ./build/sender ...` on a 10 MB file reports
      zero leaks and peak heap under 40 KB.
- [ ] Killing the receiver mid-transfer makes the sender exit non-zero after
      `MAX_RETRIES`, printing the resume hint.

## Notes

The "ignore stale ACK without restarting the timer" rule is subtle and worth a
comment in the code. If you reset the deadline on every received packet, a peer
that floods old ACKs keeps you alive but never lets you time out and
retransmit — a livelock that only shows up under loss.

Measure throughput once it works. Stop-and-wait on a LAN with 1 KB blocks is
bounded by round-trip time: roughly `block_size / RTT`. Knowing your number and
being able to explain why it is far below link capacity is a likely question at
the defence, and it is the honest answer to report question 3.
