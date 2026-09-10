<!-- labels: area:tests,type:chore -->
<!-- milestone: M4 — Delivery -->
<!-- depends: 12, 14 -->
# Test harness: reproducible evidence for every claim

## Goal

Turn the acceptance criteria scattered across the backlog into scripts anyone
can run, so the defence is a demo rather than a story.

## Scope

`tests/` shell scripts, each self-contained, each exiting non-zero on failure:

| Script                  | What it proves                                                |
| ----------------------- | -------------------------------------------------------------- |
| `run.sh`                | Runs everything below; wired to `make test`.                    |
| `test_unit.sh`          | The C unit tests from issues #02 and #03.                       |
| `test_sizes.sh`         | 0 B, 1 B, 1023 B, 1024 B, 1025 B, 1 MB, 100 MB — hashes match.   |
| `test_lossy.sh`         | Same, under `UFT_DROP_RATE=0.3` and `UFT_CORRUPT_RATE=0.1`.     |
| `test_resume.sh`        | 500 MB, `kill -9` the sender three times, final hash matches.    |
| `test_concurrent.sh`    | Five clients, five distinct files, all hashes match.            |
| `test_same_file.sh`     | Two clients, same file: one wins, one gets `SESSION_BUSY`.      |
| `test_web.sh`           | Polls `/files` during a transfer, asserts the status transition.|
| `test_1gb.sh`           | The full 1 GB requirement. Slow; excluded from `run.sh`.        |

Shared helpers in `tests/lib.sh`: allocate a temp directory, generate a random
file of size N with `dd if=/dev/urandom`, start the receiver on a free port,
wait for it to be ready, hash two files and compare, tear everything down in a
`trap`.

Rules:

- Never write to `$HOME` or a fixed path. `mktemp -d` and clean up on exit.
- Pick ports from an environment variable with a random default so two people
  can run the suite on the same lab machine.
- Every script prints a one-line PASS/FAIL summary, and the whole suite prints
  a table at the end.
- Assert memory discipline: run one transfer under `valgrind
  --tool=massif` (or read peak RSS from `/proc`) and fail if either binary
  exceeds 1 MB RSS. That is the machine-checkable form of the 32 KB rule.

## Acceptance criteria

- [ ] `make test` runs green on a clean checkout in under five minutes.
- [ ] `tests/test_1gb.sh` passes at least once and its runtime is recorded in
      the README.
- [ ] Every script fails loudly if a binary is missing rather than passing
      vacuously — verify by deleting `build/` and running the suite.
- [ ] The suite leaves no processes and no temp directories behind (`ps`,
      `ls /tmp` before and after).

## Notes

Write `test_resume.sh` early, even before issue #11 is finished — a failing test
that describes the requirement is the most useful thing you can hand the person
implementing it.

Generating a 1 GB random file takes a while and eats disk. Use
`/dev/urandom` once, cache it in the temp dir, and let `test_1gb.sh` reuse it
across runs via an environment variable pointing at a fixture path.
