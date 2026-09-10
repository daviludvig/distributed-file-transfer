<!-- labels: area:receiver,type:feature -->
<!-- milestone: M1 — Happy path -->
<!-- depends: 04 -->
# Receiver: CLI, control loop and fork-per-session

## Goal

The receiver's front door: parse arguments, listen on the control port, and turn
each valid HELLO into an isolated child process with its own data socket
(PROTOCOL.md §4).

## Scope

CLI, both arguments optional as the brief allows:

```
receiver [-p PORT] [-d DIRECTORY]
defaults: PORT=9000, DIRECTORY=$HOME
```

Validate the directory exists and is writable at startup and fail loudly if not
— discovering this after a 1 GB upload is unacceptable.

Control loop:

1. `net_recv` on the control socket (blocking, no timeout).
2. `uft_unpack`; drop anything that is not a well-formed HELLO.
3. `uft_parse_hello`; on rejection send `ERR BAD_REQUEST` and continue.
4. Create the data socket, `net_bind(fd, 0)`, read back the port `P`.
5. `fork()`.
   - Child: close the control socket, `session_run(data_fd, ...)`, `_exit()`.
   - Parent: close the data socket, send `HELLO_ACK{sid, P, block_size,
     resume_from}` from the control socket, loop.
6. `session_id` = non-zero random `uint32`.

For this issue `resume_from` is hard-coded to `0`; issue #11 makes it real.
Leave a `TODO(#11)` so the seam is visible.

Signal handling: `sigaction(SIGCHLD, {.sa_handler = SIG_IGN})` so children are
reaped by init and never become zombies. `SIGINT`/`SIGTERM` set a flag that
breaks the accept loop and lets the parent exit cleanly.

## Acceptance criteria

- [ ] `./build/receiver` with no arguments listens on `0.0.0.0:9000` and logs
      the effective directory.
- [ ] A malformed or oversized HELLO is answered with `ERR BAD_REQUEST` and
      does not fork.
- [ ] Three concurrent HELLOs produce three children on three distinct ports;
      verify with `ps --forest` and `ss -ulnp`.
- [ ] After 50 sequential sessions, `ps` shows no zombie (`Z`) processes and
      the parent's open fd count (`ls /proc/$(pgrep receiver)/fd | wc -l`) is
      unchanged from startup.
- [ ] Ctrl-C exits with status 0 and no leaked sockets.

## Notes

The parent binds the data socket *before* forking on purpose — it is the only
way the parent can name port `P` in HELLO_ACK. Read PROTOCOL.md §4 before
starting; the alternative designs are discussed there and rejected.

The fd hygiene in step 5 is not cosmetic. If the child keeps the control socket
open, it can receive another client's HELLO; if the parent keeps the data
socket open, it steals DATA packets from its own child. Both bugs look like
random packet loss and cost hours.
