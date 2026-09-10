# Implementation backlog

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

## Suggested split for a 3-person group

Vertical slices, so nobody is blocked waiting on someone else's module:

| Person | Owns                                                        |
| ------ | ----------------------------------------------------------- |
| A      | 02, 03, 06, 07 — the sender and the shared codec.           |
| B      | 04, 05, 08, 09 — the receiver and its process model.        |
| C      | 10, 11, 14, 15 — persistence, resume and the web server.    |
| All    | 01 together on day one; 12, 13, 16, 17 pair up.             |

01–04 must land before the split, otherwise A and B will invent two
incompatible header layouts. Merge them first, on `main`, same day.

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
