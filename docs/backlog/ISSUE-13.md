<!-- labels: area:receiver,type:hardening -->
<!-- milestone: M2 — Reliability -->
<!-- depends: 12 -->
# Process lifecycle: idle timeouts, signals and resource limits

## Goal

Make the receiver survivable as a long-running service: no zombie children, no
fd leaks, no session that hangs forever because a client vanished.

## Scope

- **Idle timeout.** Every child sets `SO_RCVTIMEO` to `SESSION_IDLE_S`. On
  timeout it logs the session id, block reached and peer, then exits leaving the
  `.part` and `.meta` for a future resume.
- **Session cap.** Refuse to fork beyond `MAX_SESSIONS` (32) concurrent
  children; answer further HELLOs with `ERR` and a message. Track the count by
  incrementing on fork and decrementing in a `SIGCHLD` handler — which means
  replacing `SIG_IGN` from issue #05 with a real handler that loops
  `waitpid(-1, NULL, WNOHANG)` until it returns 0.
- **Async-signal-safety.** The handler may only touch a
  `volatile sig_atomic_t` and call `waitpid`. No `printf`, no `malloc`. Set a
  flag; do the logging in the main loop.
- **Graceful shutdown.** `SIGINT`/`SIGTERM` set a flag; the parent stops
  accepting, logs how many children are still running, and exits without
  killing them — in-flight transfers finish or time out on their own.
- **Restart on `EINTR`.** With a real `SIGCHLD` handler, every blocking call in
  the parent can now return `EINTR`. Confirm the wrappers from issue #04 retry.
- **fd hygiene.** Add a debug-level log of the parent's open fd count every
  N handshakes so a leak shows up in testing rather than after an hour.

## Acceptance criteria

- [ ] 200 sequential transfers: parent's fd count and RSS are flat from first
      to last (`ls /proc/PID/fd | wc -l`, `ps -o rss=`).
- [ ] No process ever enters state `Z` — check with a `while` loop during a
      concurrency test.
- [ ] Starting 40 concurrent senders against `MAX_SESSIONS=32`: exactly 32
      proceed, 8 receive a clear error, and the receiver stays healthy.
- [ ] Killing a sender with `kill -9` frees the child within `SESSION_IDLE_S`,
      confirmed by `ps`.
- [ ] `SIGTERM` to the parent while three transfers run: parent exits 0, the
      three children continue and complete.

## Notes

The `SIGCHLD` handler is the classic C trap in this project. `waitpid` must be
in a loop: signals are not queued, so three children exiting at once can deliver
a single `SIGCHLD`, and a handler that reaps one leaves two zombies. Save and
restore `errno` inside the handler — clobbering it corrupts the error handling
of whatever the main loop was doing.

This is unglamorous work that is very likely to be probed at the defence. It is
also the difference between a program that demos and a program that runs.
