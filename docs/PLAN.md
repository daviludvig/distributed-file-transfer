# Project plan

Task descriptions live in [GitHub issues](https://github.com/daviludvig/distributed-file-transfer/issues),
grouped by milestone. This file holds only what issues express poorly:
who we are, what depends on what, and how we agreed to work.

The wire protocol is specified in [`PROTOCOL.md`](PROTOCOL.md). It is the
contract every issue refers to — read it before opening any of them.

## Group

| Name                          | Enrolment |
| ----------------------------- | --------- |
| Davi Ludvig Longen Machado    | 23100473  |
| Clara Rosa Oliveira Gonçalves | 22103511  |
| Julia Macedo de Castro        | 23250860  |

These names must appear verbatim in `README.md`, in a header comment of every
`main.c` and `main.go`, and on the report's cover page. The brief is explicit
that names absent from the delivered artifacts are not graded.

## Milestones

| Milestone         | Issues | Outcome                                              |
| ----------------- | ------ | ---------------------------------------------------- |
| M0 — Foundation   | #1–#4  | Build system and the primitives every process shares. |
| M1 — Happy path   | #18, then #5–#9 | #18 is the walking skeleton: one block, end to end, through all three programs. #5–#9 widen it into a real transfer. |
| M2 — Reliability  | #10–#13| Loss, corruption, concurrency and resume are handled. |
| M3 — Web server   | #14    | `GET /files` reports availability and progress.       |
| M4 — Delivery     | #15–#17| Evidence, docs, and the report.                       |

## Dependency graph

```
#1 scaffolding
 ├─ #2 crc32 ──┐
 ├─ #3 codec ──┼─ #4 net helpers
 │             │
 │             │
 └──── #18 walking skeleton ── one block, sender → receiver → web server
        │
        │  everything below widens the skeleton; nothing rewrites it
        │
 ┌──────┴──────────────┐
 │                     │
 #6 sender handshake   #5 receiver control loop
 │                     │
 #7 sender data loop   #8 receiver data loop
 └──────┬──────────────┘
        #9 FIN + verify + rename
        │
        #10 meta sidecar ─ #11 resume ─ #12 locking/dedup ─ #13 lifecycle
        │
        #14 web server
        │
        #15 test harness ─ #16 README ─ #17 report
```

## Sequencing

Who takes what is tracked with GitHub issue assignees, not here. What does not
change with the assignment:

- **#1–#4 must land before work splits up.** They define the header layout, the
  codec and the socket wrappers. Two people starting the sender and the receiver
  in parallel without them will invent two incompatible wire formats and find
  out during integration. Merge all four on `main` the same day.
- **#18 comes next, and the whole group builds it.** It is a walking skeleton:
  one 1 KB file crossing all three programs with the real wire format, the real
  `fork()` model and the real `.part`/`.meta`/`rename` on disk. It settles every
  decision that is expensive to change while the workload is still small enough
  to debug packet by packet. Only after it is green does the work split — and
  from there every issue adds a loop or a guard around a seam that already
  exists, rather than rewriting a module.
- **#6/#7 (sender) and #8 (receiver) are the two halves of one algorithm.**
  Whoever owns them will be debugging against each other for that whole week —
  they should work side by side, not asynchronously.
- **#10, #11, #14 and #15 are the schedule's slack.** They progress
  independently once #9 lands, and #14 and #15 have no C dependencies at all,
  so they can absorb delay if the transfer loop takes longer than expected.
- **#12 and #13 cross module boundaries** — locking and HELLO deduplication sit
  between the receiver and the persistence layer; process lifecycle is receiver
  code but its signal handling has to be understood by whoever explains the
  concurrency model. Pair on both.

Everyone defends the whole system at the presentation, not just the part they
wrote. Budget time near the end for each person to read the modules they did
not implement.

## Course alignment

The lecture decks are in `docs/sources/` (gitignored — they are the professor's
material, not ours). Three points connect directly to design decisions and
should be used in the defence and the report.

**The session layer is our `.meta`.** Deck 04 (*Revisão de Redes*), slide
"Camada de Sessão": *"Estados de verificação (checkpoints) são armazenados para
permitir re-estabelecimento da comunicação em caso de queda da comunicação.
Exemplo: Retomar transferências de arquivos."* That is precisely what
PROTOCOL.md §7.1 specifies, down to the example. Use the word **checkpoint**
for `blocks_committed` and frame the resume mechanism as implementing session
semantics on top of a connectionless transport — the vocabulary is the
professor's own.

**The three programs are a three-tier architecture.** Deck 07
(*Arquiteturas*), slide "Servidor Multicamadas": client → upload server → web
server matches the *Three-Tiered* model, with the filesystem as the boundary
between the last two tiers. Worth one slide in the defence.

**Deck 05 (*Sockets*) is the operational reference for #4.** It gives the exact
UDP call sequence (`socket` → `bind` → `recvfrom`/`sendto` → `close`), the
`sockaddr_in` layout, and the `errno` codes. Follow it, with two deliberate
deviations to be ready to justify:

- The deck's examples pass `MSG_WAITALL` to `recvfrom` and `MSG_CONFIRM` to
  `sendto`. We pass `0`. `MSG_WAITALL` is meaningful for stream sockets; on
  `SOCK_DGRAM` each call already returns exactly one datagram, so it changes
  nothing. `MSG_CONFIRM` is a Linux-specific hint to the link layer about ARP
  cache validity and has no bearing on delivery.
- The deck reaches timeouts via `fcntl(O_NONBLOCK)`. We use
  `setsockopt(SO_RCVTIMEO)`, which expresses "block until the RTO expires"
  directly instead of forcing a polling loop around `EAGAIN`.

**Expect this question at the defence.** Deck 05, Exercise 4, teaches a
concurrent server as a *thread pool with a counting semaphore*. We chose
`fork()` per session instead. The answer is not "processes are better" — it is
that our sessions share no mutable state, each owns one socket and one file, and
process isolation makes a crashed or wedged session unable to affect the others
or leak its `flock` (the kernel releases it on exit). A thread pool would need
explicit synchronisation on the session table for no benefit at this scale, and
a fixed pool would cap concurrent transfers at the pool size — with `fork()` the
cap is an explicit policy (`MAX_SESSIONS`, #13) rather than an artifact.
Whoever presents #12 and #13 should be able to give that answer without notes.

## Working agreement

- One branch per issue: `<issue-number>-short-slug`. One PR per issue, closing
  it with `Closes #N`.
- Everything — code, comments, commit messages, identifiers, docs — in English.
  The report PDF may be in Portuguese; confirm with the professor.
- No PR merges without a build (`make`) and the issue's acceptance criteria
  demonstrably met. Paste the terminal output into the PR.
- Compiler flags are non-negotiable: `-Wall -Wextra -Werror -std=c11`. Warnings
  in C are usually latent bugs, and the ones this project can hit (implicit
  conversions on `size_t`, unused results from `read`/`write`) are exactly the
  kind that corrupt a 1 GB file at byte 900 million.
- Capture terminal output while running the acceptance tests for #7, #11 and
  #12. That output is the report's evidence section and cannot be
  reconstructed convincingly afterwards.
