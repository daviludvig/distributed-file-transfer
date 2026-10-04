# UFT — UDP File Transfer Protocol v1

Wire specification for the sender/receiver pair. This document is the contract:
every implementation issue refers back to a section here. If the code and this
file disagree, the code is wrong until this file is amended by a PR.

All multi-byte integers are **big-endian** (network byte order). Structs are
never `memcpy`'d onto the wire — every field is packed and unpacked byte by
byte, because struct padding and host endianness are not portable.

---

## 1. Constants

| Name              | Value    | Rationale                                                        |
| ----------------- | -------- | ---------------------------------------------------------------- |
| `UFT_VERSION`     | `1`      | Bumped on any incompatible wire change.                          |
| `DEFAULT_PORT`    | `9000`   | Control port the receiver listens on.                            |
| `BLOCK_SIZE`      | `1024`   | Payload bytes per DATA packet. Keeps the datagram under a typical 1500-byte MTU, so IP never fragments it. |
| `HEADER_SIZE`     | `20`     | Fixed header, see §2.                                            |
| `MAX_DATAGRAM`    | `1044`   | `HEADER_SIZE + BLOCK_SIZE`.                                      |
| `MAX_NAME_LEN`    | `255`    | Basename only, no directory separators.                          |
| `MEM_BUDGET`      | `32768`  | Hard cap from the assignment. See §9.                            |
| `RTO_INITIAL_MS`  | `500`    | Initial retransmission timeout.                                  |
| `RTO_MAX_MS`      | `4000`   | Backoff ceiling.                                                 |
| `MAX_RETRIES`     | `10`     | Consecutive timeouts before the sender gives up.                 |
| `SESSION_IDLE_S`  | `60`     | Receiver child exits after this long with no packet.             |
| `META_CHECKPOINT` | `256`    | Blocks between `.meta` durability checkpoints (§7).              |
| `MAX_SESSIONS`    | `32`     | Receiver children alive at once, lingering ones included. A HELLO past it gets `SESSION_BUSY`. |

A 1 GB file is `1073741824 / 1024 = 1048576` blocks, which is why `seq` is 64
bits and not 32.

---

## 2. Packet header

Every packet, in both directions, starts with the same 20-byte header.

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|     type      |     flags     |         payload_len           |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                          session_id                           |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                                                               |
+                             seq                               +
|                                                               |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                            crc32                              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

| Field         | Offset | Size | Meaning                                                              |
| ------------- | -----: | ---: | -------------------------------------------------------------------- |
| `type`        |      0 |    1 | Message type, §3.                                                    |
| `flags`       |      1 |    1 | Reserved, MUST be `0` and MUST be ignored on receipt.                |
| `payload_len` |      2 |    2 | Bytes of payload following the header. `0 .. BLOCK_SIZE`.            |
| `session_id`  |      4 |    4 | `0` for HELLO; server-assigned thereafter. §4.                       |
| `seq`         |      8 |    8 | Absolute block index for DATA/ACK. Meaning varies per type, §3.      |
| `crc32`       |     16 |    4 | CRC-32 (IEEE 802.3, poly `0xEDB88320`) over the whole datagram with these 4 bytes set to zero. |

**Why CRC-32 when UDP already has a checksum.** The UDP checksum is 16 bits,
optional on IPv4, and covers only one hop's worth of assumptions. The
assignment demands transfer "without losing packets"; a per-packet CRC lets the
receiver *detect* a mangled datagram and silently drop it, which the
stop-and-wait timer then turns into a retransmission. Corruption becomes loss,
and loss is already handled.

**Receiver-side validation order.** Drop the datagram silently (no ERR, no ACK)
if any of these fail — an attacker or a bit flip must never be able to advance
session state:

1. `len >= HEADER_SIZE`
2. `payload_len == len - HEADER_SIZE`
3. recomputed `crc32` matches
4. `type` is known
5. `session_id` matches the session (except for HELLO)

---

## 3. Message types

| Type   | Name        | Direction | `seq` means                        |
| ------ | ----------- | --------- | ---------------------------------- |
| `0x01` | `HELLO`     | S → R     | 0 (unused)                         |
| `0x02` | `HELLO_ACK` | R → S     | 0 (unused)                         |
| `0x03` | `DATA`      | S → R     | block index, 0-based               |
| `0x04` | `ACK`       | R → S     | block index being acknowledged     |
| `0x05` | `FIN`       | S → R     | total block count                  |
| `0x06` | `FIN_ACK`   | R → S     | total block count                  |
| `0x07` | `ERR`       | R → S     | 0 (unused)                         |

### 3.1 HELLO payload

```
offset  size  field
     0     8  file_size    uint64  total bytes of the file
     8     4  file_crc32   uint32  CRC-32 over the entire file content
    12     2  block_size   uint16  payload size the sender proposes
    14     2  name_len     uint16  1 .. MAX_NAME_LEN
    16     N  name         bytes   basename, not NUL-terminated, no '/' and no
                                   control bytes (< 0x20, 0x7f)
```

`file_crc32` is the **file identity**. See §6.

### 3.2 HELLO_ACK payload

```
offset  size  field
     0     4  session_id   uint32  non-zero, use in every later packet
     4     2  data_port    uint16  port the sender must talk to from now on
     6     2  block_size   uint16  authoritative block size (server may shrink)
     8     8  resume_from  uint64  first block index the receiver still needs
```

`resume_from == 0` means a fresh transfer. `resume_from == total_blocks` means
the receiver already has the whole file; the sender skips straight to FIN.

### 3.3 DATA payload

Raw file bytes. `payload_len` equals `block_size` for every block except
possibly the last one. A zero-length DATA is invalid; a zero-byte file goes
straight from HELLO_ACK to FIN.

### 3.4 ACK, FIN

Empty payload.

### 3.5 FIN_ACK payload

```
offset  size  field
     0     2  status       uint16  always 0 in v1
```

Failures travel as ERR (§3.7), so a v1 FIN_ACK always carries `0`. A sender
MUST treat a non-zero status as failure, so a later version can use the field.

### 3.6 ERR payload

```
offset  size  field
     0     2  code         uint16  §3.7
     2     2  msg_len      uint16
     4     N  msg          bytes   human-readable, English, for logs only
```

### 3.7 Error codes

| Code | Name               | Meaning                                                          |
| ---: | ------------------ | ---------------------------------------------------------------- |
|    1 | `SESSION_BUSY`     | Another session holds the lock on this file's `.part` (§7.2), or the receiver is at `MAX_SESSIONS`. Either way: retry later. |
|    2 | `IDENTITY_CONFLICT`| Same name in progress but a different `file_crc32`/`file_size`.  |
|    3 | `IO_ERROR`         | `pwrite`/`open`/`link` failed on the receiver, or 999 copies of the name already exist. |
|    4 | `CRC_MISMATCH`     | Whole-file CRC did not match at FIN time.                        |
|    5 | `NO_SPACE`         | `ENOSPC` while writing.                                          |
|    6 | `BAD_REQUEST`      | Malformed HELLO, oversized name, path separator in name.         |
|    7 | `TOO_LARGE`        | `file_size` exceeds the receiver's configured maximum.           |
|    8 | `INTERNAL`         | The receiver could not set up the session (socket, bind, fork).  |


**ERR rules.**

1. **ERR carries the `session_id` of the session it ends.** The control port,
   which answers before any session exists, sends `0`.
2. **ERR is the only failure channel.** FIN_ACK means success; its `status` is
   always `0` in v1 (§3.5).
3. **The final reply is repeated on demand.** ERR is terminal. The child keeps
   it as its final reply and, instead of retransmitting blindly, answers every
   further packet of the session with the same datagram until
   `2 × RTO_MAX_MS` (8 s) of silence. FIN_ACK is repeated the same way
   (§7.3), so a duplicate FIN_ACK after a retransmitted FIN is normal, not an
   error.

A sender that is still waiting retransmits at least every `RTO_MAX_MS`, so two
of those in silence mean it either got the reply or gave up. Waiting the full
`SESSION_IDLE_S` instead would pin every finished child for a minute.

---

## 4. Session establishment

The receiver uses the TFTP model: the well-known port only does handshakes, and
each transfer moves to its own ephemeral port. This is what lets concurrent
clients coexist without a shared multiplexing table.

```
 sender                       receiver:9000            receiver child
   |                                |                        |
   |-- HELLO (session_id=0) ------->|                        |
   |                                | bind(port 0) -> P      |
   |                                | fork()  ---------------> (inherits fd)
   |<-- HELLO_ACK {sid, P, resume} -|                        |
   |                                                         |
   |-- DATA seq=resume ------------------------------------->| (to port P)
   |<-- ACK seq=resume --------------------------------------|
   |                          ... stop and wait ...           |
```

Notes that matter:

- The **parent** creates and binds the data socket (port `0`, kernel assigns)
  *before* forking, so it knows `P` and can put it in HELLO_ACK. The child
  simply inherits the file descriptor. The alternative — having the child reply
  and the sender learn `P` from the source address of the reply — works too but
  couples correctness to `recvfrom` source inspection; carrying the port
  explicitly is easier to read and to debug with `tcpdump`.
- The parent closes the data socket right after forking; the child closes the
  listening socket. Leaking either causes confusing "port already in use" and
  half-delivered packets.
- The child pins the peer: it only accepts packets whose source address and port
  equal the sender that issued the HELLO, and whose `session_id` matches.
- `session_id` is a random non-zero `uint32` (seeded from `getpid()` and
  `time()`), used to reject stale datagrams from a previous run of the same
  client that reused the same source port.

Setup failures are reported differently depending on when they happen. Before
the HELLO_ACK is sent, the parent answers ERR on the control port and the
sender sees it. After the HELLO_ACK, the sender has already switched to the
data port and ignores datagrams from port 9000, so a late failure is logged
and the session is simply dropped; the sender recovers by timing out.

### 4.1 Duplicate HELLO

HELLO_ACK can be lost, so the sender retransmits HELLO. The parent MUST NOT
fork a second child for it — two children writing the same `.part` corrupts the
file. The parent keeps a small fixed-size table of recent handshakes keyed by
`(source IP, source port, file_crc32, file_size)` and, on a hit, replays the
same HELLO_ACK instead of forking. Entries expire after `SESSION_IDLE_S`.

**Restarted sender.** A HELLO for the same file (`name`, `file_crc32`,
`file_size`) from the same source IP but a *different* source port comes from
a new sender process: the previous one was killed, and its child sits idle on
the `.part` for up to `SESSION_IDLE_S`. The parent stops that child with
`SIGTERM`, only after `waitpid(pid, WNOHANG)` confirms it is still its own
running child, and forks a new one, which resumes from the `.meta` at once.
The table keeps each child's pid for this. This check ignores the entry's age:
a long transfer's handshake can be older than `SESSION_IDLE_S` while its child
is still alive.

Accepted cost: two uploads of the same file from the same host at the same
time look like a restart. The first sender loses its session and exits with a
timeout; the stored file is still correct.

The `flock` in §7.2 is the second line of defence: another host, or an entry
the table already evicted.

---

## 5. Stop-and-wait

### 5.1 Sender

```
next = resume_from
while next < total_blocks:
    read block `next` from the file with pread(fd, buf, n, next * block_size)
    rto = RTO_INITIAL_MS ; tries = 0
    loop:
        sendto(DATA, seq=next)
        if recv ACK with seq == next within rto:   next++ ; break
        if recv ACK with seq <  next:              continue        # stale, ignore
        if recv ERR:                               abort with the code
        tries++ ; if tries == MAX_RETRIES: abort
        rto = min(rto * 2, RTO_MAX_MS)
send FIN, wait for FIN_ACK with the same retransmission policy
```

The timeout comes from `setsockopt(SO_RCVTIMEO)`, not from `select`/`poll` —
one socket, one outstanding packet, so a blocking read with a timeout is the
honest expression of the algorithm.

Exponential backoff resets to `RTO_INITIAL_MS` on every successful ACK, so one
lost packet does not permanently slow the transfer.

### 5.2 Receiver child

State is a single counter, `expected` (the next block index it needs). It
starts at the `resume_from` the parent announced in HELLO_ACK (§6); the child
is handed that number and never recomputes it, so both sides agree.

| Incoming `DATA seq` | Action                                                      |
| ------------------- | ----------------------------------------------------------- |
| `== expected`       | `pwrite` at `seq * block_size`, `expected++`, send `ACK seq` |
| `== expected - 1`   | Do **not** write. Re-send `ACK seq`. Our previous ACK was lost. |
| anything else       | Ignore silently.                                            |

Re-ACKing the previous block is what breaks the deadlock when an ACK is lost:
without it the sender retransmits forever while the receiver waits for a block
it will never be sent.

Because stop-and-wait admits exactly one outstanding block, "everything up to
`expected - 1` is on disk" is an invariant, and the receiver needs no bitmap or
reassembly buffer — a single integer captures the whole transfer state. That
integer is also exactly what resume needs (§6).

### 5.3 Why an absolute `seq` and not a 1-bit alternating flag

Textbook stop-and-wait needs one bit. We use the absolute block index because
it costs 7 extra bytes per packet and buys: unambiguous duplicate detection
across a restart, a `seq` that doubles as the file offset, and a resume point
that is already in the protocol rather than bolted on. `seq & 1` is still the
alternating bit if you want to point at it during the defence.

---

## 6. File identity and resume

`file_crc32` (CRC-32 over the entire file content) plus `file_size` identify a
file. The sender computes it up front by streaming the file through a 32 KB
buffer — the same code path the receiver uses to verify at FIN time.

Cost: one extra full read of the file on the sender. On a LAN transfer of a 1 GB
file this is a rounding error next to the transfer itself, and it buys a real
end-to-end integrity guarantee rather than a name-and-size heuristic that two
different files can collide on.

Resume flow after the sender is killed mid-transfer:

1. Sender restarts, recomputes `file_crc32`, sends HELLO.
2. Receiver looks for `<dir>/.<name>.<crc32hex>.part` and its `.meta`.
3. If both are found and the meta's `name`/`size`/`crc32`/`block_size` match
   the HELLO, it replies `resume_from = min(blocks_committed, whole blocks in
   the .part)`, counting a `.part` that reached `file_size` as complete.
   Otherwise (either file missing, a malformed `.meta`, any mismatch)
   `resume_from = 0`.
4. If a `.part` for the same name exists but with a *different* crc32, that is a
   different file being uploaded under the same name: the receiver starts a
   separate `.part` (the crc32 is in the filename, so they cannot collide) and
   resolves the final-name clash when it publishes the file (§7.3).

Why the minimum: the `.meta` only promises what the `.part` holds, and they
are two files. If the `.part` is shorter than the watermark (truncated by
hand, or its tail lost in a crash), trusting the `.meta` would skip blocks
that are not there. The gap would hold zeros that only the FIN-time CRC
catches, after the whole file was sent. Answering 0 when in doubt costs time,
never correctness.

Note the receiver may answer with a `resume_from` slightly behind what it
actually has on disk, because of checkpointing (§7). Re-sending a few blocks is
harmless: `pwrite` at a fixed offset is idempotent.

---

## 7. Receiver storage layout

Given a receiver directory `D`, a file `report.pdf` with CRC `a1b2c3d4`:

| Path                              | Role                                       |
| --------------------------------- | ------------------------------------------ |
| `D/.report.pdf.a1b2c3d4.part`     | Partial data, written with `pwrite`.       |
| `D/.report.pdf.a1b2c3d4.meta`     | Sidecar state, see below.                  |
| `D/report.pdf`                    | Final file, created by `link()` at FIN.    |

The dot prefix keeps in-flight files out of casual `ls` and gives the web server
an unambiguous rule for the `transferring` status.

### 7.1 `.meta` format

Line-oriented `key=value` UTF-8 text. Chosen over a binary struct so that the
Go web server can read it with `bufio.Scanner` and no shared header, and so a
human can `cat` it during the defence.

```
version=1
name=report.pdf
size=1073741824
crc32=a1b2c3d4
block_size=1024
blocks_committed=45123
updated_at=1757462400
```

`blocks_committed` is the durability watermark: **every byte of blocks
`0 .. blocks_committed-1` is on disk.** It is rewritten (truncate + write +
`fsync`) every `META_CHECKPOINT` blocks and once more at FIN.

Checkpointing rather than per-block fsync is a deliberate throughput trade: at
1 KB blocks, fsync per block would dominate the transfer time, and the only
cost of a coarse watermark is re-sending at most `META_CHECKPOINT` blocks after
a crash.

### 7.2 Locking

The child acquires `flock(fd, LOCK_EX | LOCK_NB)` on the `.part` descriptor
before writing a single byte. Failure means another session owns this file:
reply `ERR SESSION_BUSY` and exit. A restart from the same host
does not end here: the parent stopped the old child first (§4.1). That
`SIGTERM` is asynchronous, so the new child retries the lock up to 10 times,
50 ms apart, before answering `SESSION_BUSY`; a real conflict (another host)
is still answered within half a second.

The lock is released implicitly when the child exits, which is exactly the
behaviour we want — no cleanup path can forget it.

### 7.3 Completion

On FIN, in this order:

1. `fsync` the `.part`.
2. Verify the on-disk size equals `size`.
3. Stream the `.part` through the 32 KB buffer and recompute CRC-32.
4. On mismatch → `ERR CRC_MISMATCH`, keep the `.part` (it may be resumable),
   linger (§3.7), exit.
5. Publish under a free name: `link()` the `.part` to `D/report.pdf`; on
   `EEXIST`, try `report (1).pdf`, `report (2).pdf`, … up to 999, then
   `ERR IO_ERROR`. The suffix goes before the last dot (`a.tar (1).gz`), or at
   the end when there is none or the name starts with it (`.rc (1)`).
6. `unlink()` the `.part` name. The file now lives under the final name only.
7. `unlink()` the `.meta`.
8. Send `FIN_ACK status=0`. Keep it as the final reply and linger (§3.7), then
   exit.

`link` rather than `rename`: `rename` silently replaces an existing file,
while `link` fails with `EEXIST`. Testing whether a name is free and taking it
is that one call, so two sessions finishing at once cannot both choose the
same name. Like `rename`, `link` is atomic: a reader sees no file or the whole
file under the final name, never half of it. The same file uploaded twice is
stored twice, as `report.pdf` and `report (1).pdf`.

Step 7 before step 8 matters: if we ACKed first and crashed, a stale `.meta`
would make the web server report a completed file as still transferring.

> **Assignment footnote check.** The brief forbids invoking native commands via
> `system()`/`popen()`/`exec()`. `fsync(2)`, `link(2)` and `rename(2)` here are direct
> syscalls, not spawned commands. Confirm this reading with the professor before
> the defence; the fallback is to drop `fsync` and rely on `META_CHECKPOINT`
> alone, which costs nothing in the client-crash scenario the brief actually asks
> about.

---

## 8. Web server view

`GET /files` walks the receiver directory, no IPC with the receiver at all —
the filesystem *is* the shared state, which is why the layout in §7 is part of
the protocol and not an implementation detail.

```json
{
  "directory": "/home/lud/uploads",
  "generated_at": 1790906100,
  "files": [
    { "name": "report.pdf", "size": 1073741824, "status": "available",
      "modified_at": 1790906000 },
    { "name": "video.mp4",  "size": 524288000,  "status": "transferring",
      "bytes_received": 46206976, "progress": 0.088, "modified_at": 1790906101 }
  ]
}
```

- A regular file with no leading dot → `available`, `size` and `modified_at`
  from `stat`.
- A `.part` with a valid `.meta` beside it → `transferring`. `name` and `size`
  come from the `.meta`; `bytes_received` is the `.part`'s size on disk
  (clamped to `size`) and `modified_at` its last write. Blocks are written in
  order, so the `.part` grows with every one, while `blocks_committed` only
  moves at checkpoints.
- The same pair whose `.part` has not been written for `2 × SESSION_IDLE_S`
  → `stale`: the child gave up, and the upload only waits for a resume.
- Anything else hidden (a `.meta`, a `.meta.tmp`, a `.part` without a usable
  `.meta`) is never listed.
- `bytes_received` and `progress` appear only on unfinished uploads, and are
  present even when `0`.

---

## 9. The 32 KB memory rule

The assignment caps in-memory file data at 32768 bytes. Concretely:

- **Never** `malloc(file_size)` or `mmap` the file. Both sender and receiver
  touch the file only through `pread`/`pwrite` at explicit offsets.
- The sender's live buffers are one `MAX_DATAGRAM` (1044 B) packet buffer plus
  one 32 KB buffer used *only* during the initial CRC pass — and that buffer is
  freed before the transfer loop starts.
- The receiver child holds one `MAX_DATAGRAM` buffer during transfer, and
  allocates the 32 KB CRC buffer only during the FIN verification.

Put `_Static_assert(BLOCK_SIZE + HEADER_SIZE <= MEM_BUDGET, ...)` in
`protocol.h` so this is enforced by the compiler and visible to the grader.

---

## 10. Failure-injection hooks

For the defence you must be able to *demonstrate* reliability, not assert it.
Both binaries read two environment variables at startup:

| Variable        | Effect                                                     |
| --------------- | ---------------------------------------------------------- |
| `UFT_DROP_RATE` | Probability (0.0–1.0) of discarding an outgoing datagram.   |
| `UFT_CORRUPT_RATE` | Probability of flipping one random bit before sending.   |

They are applied inside the send wrapper, so a single choke point covers every
packet type in both processes. With `UFT_DROP_RATE=0.3` the transfer must still
complete with a byte-identical result — that is the demo for report question 1.
