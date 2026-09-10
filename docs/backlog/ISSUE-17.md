<!-- labels: area:docs,type:chore -->
<!-- milestone: M4 — Delivery -->
<!-- depends: 16 -->
# Report PDF: the three required questions

## Goal

The separate `.pdf` the brief requires, answering three questions with a use
case and a diagram each. This is graded independently of the code.

## Scope

Deliver `docs/report/report.pdf` plus its source (Markdown + a diagram tool, or
LaTeX — your call, but commit the source, not only the PDF).

Cover page: course (INE5418 — Computação Distribuída), semester (2026/2),
assignment title, and the full name plus enrolment number of every member:

- Davi Ludvig Longen Machado (23100473)
- Clara Rosa Oliveira Gonçalves (22103511)
- Julia Macedo de Castro (23250860)

The report is the one artifact that may be written in Portuguese — the brief is
in Portuguese and does not ask otherwise. Confirm with the professor; the code
and repository stay in English regardless.

### Question 1 — Retransmission and delivery guarantees

Cover, with a sequence diagram each:

- The stop-and-wait loop: one outstanding packet, `SO_RCVTIMEO`, exponential
  backoff, `MAX_RETRIES`.
- **Lost DATA** — timer fires, identical datagram retransmitted.
- **Lost ACK** — the receiver's `expected - 1` re-ACK rule, and why its absence
  deadlocks the transfer. This is the case most reports miss.
- **Corrupted packet** — per-packet CRC-32 turns corruption into loss, which
  the timer already handles. Explain why UDP's own checksum is not enough.
- **The required client-failure scenario** — the diagram the brief asks for:
  sender killed at block N, `.part` and `.meta` on disk, sender restarts,
  recomputes `file_crc32`, HELLO, receiver answers `resume_from =
  blocks_committed`, transfer continues, final whole-file CRC verifies.
  Mention that `resume_from` may lag the true disk state by up to
  `META_CHECKPOINT` blocks and why re-sending them is safe (idempotent
  `pwrite`).
- Close with the end-to-end guarantee: per-packet CRC plus whole-file CRC plus
  atomic rename means the file under its final name is bit-identical or absent.

Use the real terminal output from `tests/test_resume.sh` as the use case, not a
hypothetical.

### Question 2 — Concurrent clients

- The fork-per-session model and the ephemeral-port handshake, with a diagram
  showing two clients, one control port and two data ports.
- Why isolation by process: no shared session table, no locks in the data path,
  a crashed session cannot take down the server.
- The duplicate-HELLO problem and the deduplication table (issue #12).
- `flock` on the `.part` as the guard against two sessions for the same file,
  and the resulting `SESSION_BUSY` behaviour.
- `MAX_SESSIONS` and what happens past it.
- Use case: the terminal output from `tests/test_concurrent.sh` and
  `tests/test_same_file.sh`, plus `ps --forest` and `ss -ulnp`.

### Question 3 — What TCP would simplify

Be specific and honest — this is where a generic answer is obvious:

- Gone entirely: the ARQ loop, sequence numbers, ACK handling, the
  retransmission timer and its backoff, duplicate detection, the per-packet CRC
  (TCP's checksum plus in-order reliable delivery covers it).
- Gone: the ephemeral-port dance — `accept()` returns a per-connection socket
  and demultiplexing is the kernel's problem. Connection teardown replaces
  FIN/FIN_ACK, and a dead peer surfaces as EOF or `ECONNRESET` rather than as a
  silence you must time out.
- Much better: throughput. Stop-and-wait sends one block per RTT; quote the
  number you measured in issue #07 against a TCP baseline (`nc`/`iperf3` if
  allowed, otherwise arithmetic) and explain the difference as window-based
  pipelining versus lock-step.
- **Unchanged** — the part worth writing, because it shows you understand where
  the real complexity lives: resume across a client crash still needs the
  `.part` + `.meta` state machine and the identity hash; concurrency still
  needs `flock`; atomicity still needs the rename; the web server's view is
  unaffected. TCP gives you a reliable byte stream, not a reliable *transfer*.
- Mention what you would lose: no control over the retransmission policy, head
  of line blocking, and a connection-per-transfer cost that matters at scale.

## Acceptance criteria

- [ ] Three questions answered, each with at least one diagram.
- [ ] All three names and enrolment numbers on the cover page.
- [ ] Diagrams are legible in print, black and white safe.
- [ ] Claims are backed by output from `tests/`, with the commands shown.
- [ ] Report source is committed alongside the PDF.
- [ ] Final `.zip` named `GrupoN-Davi-Clara-Julia.zip`, where `N` is the group
      number assigned on Moodle. Do not guess it — confirm the number before
      submitting, since the brief names the format explicitly.

## Notes

Draft the answers as you build, not at the end. Issues #07, #11 and #12 each say
to capture terminal output while running their acceptance tests — that captured
output *is* the report's evidence section, and it is impossible to reconstruct
convincingly afterwards.
