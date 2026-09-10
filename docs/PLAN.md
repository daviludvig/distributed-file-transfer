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
| M1 — Happy path   | #5–#9  | A file transfers end to end on a lossless link.       |
| M2 — Reliability  | #10–#13| Loss, corruption, concurrency and resume are handled. |
| M3 — Web server   | #14    | `GET /files` reports availability and progress.       |
| M4 — Delivery     | #15–#17| Evidence, docs, and the report.                       |

## Dependency graph

```
#1 scaffolding
 ├─ #2 crc32 ──┐
 ├─ #3 codec ──┼─ #4 net helpers
 │             │
 │      ┌──────┴──────────────┐
 │      │                     │
 #6 sender handshake     #5 receiver control loop
 │      │                     │
 #7 sender data loop     #8 receiver data loop
 └──────┬──────────────────────┘
        #9 FIN + verify + rename
        │
        #10 meta sidecar ─ #11 resume ─ #12 locking/dedup ─ #13 lifecycle
        │
        #14 web server
        │
        #15 test harness ─ #16 README ─ #17 report
```

## Ownership

Vertical slices, so nobody is blocked waiting on someone else's module:

| Owner  | Issues              | Area                                          |
| ------ | ------------------- | --------------------------------------------- |
| Davi   | #2, #3, #6, #7      | Shared codec and the sender.                   |
| Clara  | #4, #5, #8, #9      | The receiver and its process model.            |
| Julia  | #10, #11, #14, #15  | Persistence, resume, web server, test harness. |
| All    | #1                  | Together, day one.                             |
| Pairs  | #12, #13, #16, #17  | Cross-cutting; pair up.                        |

Rationale: issues #6/#7 (sender) and #8 (receiver) are the two halves of the
same algorithm, so Davi and Clara will be debugging against each other
constantly — sit together for that week. Julia's slice is the one that can
progress independently once #9 lands, and #14 and #15 have no C dependencies at
all, which de-risks the schedule if the transfer loop takes longer than
expected.

**#1–#4 must land before the split**, otherwise Davi and Clara will invent two
incompatible header layouts. Merge them first, on `main`, the same day.

The pairs on #12 and #13 should cross the boundary: #12 (locking and HELLO
deduplication) touches Clara's receiver but is really about Julia's persistence
layer; #13 (process lifecycle) is Clara's code but Davi needs to understand the
signal handling to explain it at the defence. Everyone defends the whole
system, not just their slice.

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
