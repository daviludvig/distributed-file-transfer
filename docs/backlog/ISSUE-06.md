<!-- labels: area:sender,type:feature -->
<!-- milestone: M1 — Happy path -->
<!-- depends: 04 -->
# Sender: CLI, file identity and handshake

## Goal

Everything the sender does before the first DATA packet: parse arguments, open
the file, compute its identity, and complete the handshake of PROTOCOL.md §4.

## Scope

CLI exactly as the brief specifies:

```
sender <server-ip> <path/to/file>
optional: -p PORT (default 9000)
```

Startup sequence:

1. `open(path, O_RDONLY)`; `fstat` to get the size; reject directories,
   FIFOs and anything that is not a regular file.
2. Reject `size > 1 GiB` with a clear message — the brief's stated ceiling.
3. `crc32_file()` on a 32 KB buffer to get `file_crc32`. Log the elapsed time;
   on a 1 GB file this is a visible pause and the user should know why.
4. Free the 32 KB buffer before the transfer loop (PROTOCOL.md §9).
5. Extract the basename — the receiver must never see a path.
6. Send HELLO to `server:9000`, wait `RTO_INITIAL_MS` for HELLO_ACK, retransmit
   with the same exponential backoff and `MAX_RETRIES` as the data loop.
7. On HELLO_ACK: store `session_id`, `block_size`, `resume_from`, and rebuild
   the peer address with `data_port`. Every subsequent packet goes there.
8. On `ERR`: print the code and message, exit non-zero with a distinct status
   per error class so scripts can assert on it.

Print a one-line summary before transferring:

```
uploading report.pdf (1073741824 bytes, crc32=a1b2c3d4) to 192.168.0.10:41235
resuming from block 45123 of 1048576 (4.3%)
```

## Acceptance criteria

- [ ] `./build/sender` with wrong argument count prints usage and exits 2.
- [ ] A nonexistent file, a directory, and a file without read permission each
      produce a distinct, readable error.
- [ ] Against a receiver that is not running, the sender retransmits HELLO
      `MAX_RETRIES` times with visibly doubling gaps, then exits non-zero.
- [ ] With `UFT_DROP_RATE=0.5` the handshake still completes.
- [ ] After HELLO_ACK, `ss -unp` shows the sender talking to the ephemeral port,
      not to 9000.
- [ ] A zero-byte file completes the handshake and goes straight to FIN.

## Notes

The basename extraction is a correctness requirement, not tidiness: `sender
1.2.3.4 /etc/passwd` must upload a file named `passwd`, and the receiver's
validation (#03) is the second line of defence for the same problem.

Do not use `basename(3)` from `<libgen.h>` without care — the POSIX version may
modify its argument and the GNU version has different semantics. Copy the
string first, or scan for the last `/` yourself in three lines.
