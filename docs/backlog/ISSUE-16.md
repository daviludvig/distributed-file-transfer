<!-- labels: area:docs,type:chore -->
<!-- milestone: M4 — Delivery -->
<!-- depends: 15 -->
# README: build and run instructions for all three programs

## Goal

The deliverable the brief explicitly asks for: a description document with
compilation and execution details for each process. Written in English, like
everything else.

## Scope

`README.md`, in this order:

1. **Group members** — reproduce exactly:

   | Name                          | Enrolment |
   | ----------------------------- | --------- |
   | Davi Ludvig Longen Machado    | 23100473  |
   | Clara Rosa Oliveira Gonçalves | 22103511  |
   | Julia Macedo de Castro        | 23250860  |

   The brief is blunt about this: names absent from the artifacts are not
   graded. They also go in a header comment in each `main.c` (issue #1).
2. **Overview** — three programs, one paragraph each, and the diagram from
   PROTOCOL.md §4.
3. **Requirements** — GCC with C11, GNU Make, Go (state the version), Linux.
   Say explicitly that only Berkeley sockets and the C standard library are
   used for the transfer, with no third-party library and no `system()`,
   `popen()` or `exec()` anywhere. Point at the grep that proves it.
4. **Build** — `make`, `make web`, `make DEBUG=1`, `make test`, `make clean`.
5. **Run** — a copy-pasteable three-terminal walkthrough:

   ```
   # terminal 1 — upload server
   ./build/receiver -p 9000 -d /tmp/uploads

   # terminal 2 — web server
   ./build/fileserver -p 8080 -d /tmp/uploads

   # terminal 3 — client
   ./build/sender 127.0.0.1 /path/to/file.iso
   curl -s localhost:8080/files | jq
   ```

6. **Demonstrating reliability** — how to use `UFT_DROP_RATE` and
   `UFT_CORRUPT_RATE`, and how to reproduce the resume scenario by hand.
7. **Protocol summary** — a short table of message types, linking to
   `docs/PROTOCOL.md` for the full spec.
8. **Design decisions** — five or six bullets with the *why*: absolute
   sequence numbers, per-packet CRC on top of UDP's checksum, fork-per-session
   with an ephemeral port, `.part` + `.meta` with checkpointing, atomic rename,
   filesystem-as-interface for the web server.
9. **Known limitations** — IPv4 only, `flock` not NFS-safe, stop-and-wait
   throughput bounded by RTT, `MAX_SESSIONS` cap, no encryption (out of scope
   per the brief).
10. **Repository layout** — the tree, one line per directory.

## Acceptance criteria

- [ ] Someone outside the group can go from `git clone` to a completed transfer
      using only the README. Test this literally: hand it to a classmate.
- [ ] Every command in the README is copy-pasteable and was actually run.
- [ ] All group members' full names appear.
- [ ] No Portuguese anywhere in the repository — `grep -rniE
      'não|configuração|arquivo|servidor|usuário' --include='*.c' --include='*.h'
      --include='*.go' --include='*.md' .` returns nothing.

## Notes

Write section 8 last but do not skip it. The three report questions are asking
you to defend exactly these decisions, and having them written down in your own
words two weeks earlier makes the report an editing job instead of a writing
job.
