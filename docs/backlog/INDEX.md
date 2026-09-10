# Implementation backlog

## Group

| Name                          | Enrolment |
| ----------------------------- | --------- |
| Davi Ludvig Longen Machado    | 23100473  |
| Clara Rosa Oliveira Gonçalves | 22103511  |
| Julia Macedo de Castro        | 23250860  |

These three names must appear verbatim in `README.md`, in a header comment of
every `main.c`/`main.go`, and on the report's cover page. The brief is explicit
that names absent from the delivered artifacts are not graded.

Source of truth for what gets built and in what order. Each `ISSUE-NN.md` maps
1:1 to a GitHub issue; `scripts/create-issues.sh` pushes them once `gh` is
authenticated.

Read [`../PROTOCOL.md`](../PROTOCOL.md) first — every issue below cites a
section of it and none of them should be started without it.

## Milestones

| Milestone           | Issues | Outcome                                                        |
| ------------------- | ------ | -------------------------------------------------------------- |
| M0 — Foundation     | 01–04  | Build system and the primitives every process shares.           |
| M1 — Happy path     | 05–09  | A file transfers end to end on a lossless link.                 |
| M2 — Reliability    | 10–13  | Loss, corruption, concurrency and resume are handled.           |
| M3 — Web server     | 14     | `GET /files` reports availability and progress.                 |
| M4 — Delivery       | 15–17  | Evidence, docs, and the report.                                 |

## Dependency graph

```
01 scaffolding
 ├─ 02 crc32 ──┐
 ├─ 03 codec ──┼─ 04 net helpers
 │             │
 │      ┌──────┴──────────────┐
 │      │                     │
 06 sender handshake     05 receiver control loop
 │      │                     │
 07 sender data loop     08 receiver data loop
 └──────┬──────────────────────┘
        09 FIN + verify + rename
        │
        10 meta sidecar ─ 11 resume ─ 12 locking/dedup ─ 13 lifecycle
        │
        14 web server
        │
        15 test harness ─ 16 README ─ 17 report
```

## Ownership

Vertical slices, so nobody is blocked waiting on someone else's module:

| Owner  | Issues             | Area                                          |
| ------ | ------------------ | --------------------------------------------- |
| Davi   | 02, 03, 06, 07     | Shared codec and the sender.                   |
| Clara  | 04, 05, 08, 09     | The receiver and its process model.            |
| Julia  | 10, 11, 14, 15     | Persistence, resume, web server, test harness. |
| All    | 01                 | Together, day one.                             |
| Pairs  | 12, 13, 16, 17     | Cross-cutting; pair up.                        |

Rationale for the split: issue 07 (sender stop-and-wait) and issue 08 (receiver
DATA/ACK) are the two halves of the same algorithm, so Davi and Clara will be
debugging against each other constantly — sit together for that week. Julia's
slice is the one that can progress independently once 09 lands, and 14 and 15
have no C dependencies at all, which de-risks the schedule if the transfer loop
takes longer than expected.

01–04 must land before the split, otherwise Davi and Clara will invent two
incompatible header layouts. Merge them first, on `main`, same day.

The pairs on 12 and 13 should cross the boundary: 12 (locking and HELLO
deduplication) touches Clara's receiver but is really about Julia's persistence
layer; 13 (process lifecycle) is Clara's code but Davi needs to understand the
signal handling to explain it at the defence. Everyone defends the whole
system, not just their slice.

## Working agreement

- One branch per issue: `NN-short-slug`. One PR per issue, closing it with
  `Closes #NN`.
- Everything — code, comments, commit messages, identifiers, docs — in English.
- No PR merges without a build (`make`) and the issue's acceptance criteria
  demonstrably met. Paste the terminal output into the PR.
- Compiler flags are non-negotiable: `-Wall -Wextra -Werror -std=c11`. Warnings
  in C are usually latent bugs, and the ones this project can hit (implicit
  conversions on `size_t`, unused results from `read`/`write`) are exactly the
  kind that corrupt a 1 GB file at byte 900 million.
