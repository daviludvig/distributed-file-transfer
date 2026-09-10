<!-- labels: area:build,type:chore -->
<!-- milestone: M0 — Foundation -->
<!-- depends: -->
# Repository scaffolding, Makefile and module layout

## Goal

Land the directory structure and build system so that all three programs can be
developed in parallel without merge conflicts over layout decisions.

## Scope

Create this tree (empty `.c`/`.h` stubs that compile are fine):

```
Makefile
README.md
docs/PROTOCOL.md            # already written
src/common/protocol.h       # constants + packet struct + pack/unpack decls
src/common/protocol.c
src/common/crc32.h  crc32.c
src/common/net.h    net.c   # socket helpers
src/common/log.h    log.c   # leveled logging to stderr
src/sender/main.c
src/receiver/main.c
src/receiver/session.h  session.c
src/receiver/meta.h     meta.c
web/main.go
tests/
```

`Makefile` targets:

- `make` / `make all` → `build/sender` and `build/receiver`
- `make web` → `build/fileserver` (Go)
- `make clean`
- `make test` → runs `tests/run.sh` (stub for now, exits 0)

Flags: `CFLAGS = -std=c11 -Wall -Wextra -Werror -O2 -D_GNU_SOURCE`, plus a
`make DEBUG=1` variant with `-g -fsanitize=address,undefined -O0`.

Put `protocol.h` on the include path with `-Isrc`.

## Acceptance criteria

- [ ] `make` produces both binaries from a clean checkout with zero warnings.
- [ ] `make DEBUG=1` produces sanitizer-instrumented binaries.
- [ ] `make clean` leaves the tree as `git status` sees it clean.
- [ ] `protocol.h` declares every constant from PROTOCOL.md §1 and carries the
      `_Static_assert(HEADER_SIZE + BLOCK_SIZE <= MEM_BUDGET, ...)` from §9.
- [ ] Group member names appear in a header comment of every `main.c` and in
      `README.md`.

## Notes

Object files go to `build/`, never next to sources — it keeps `make clean`
honest and `.gitignore` short.

Do this one together, in a single sitting, before splitting the work. Layout
disagreements discovered on day four are expensive.
