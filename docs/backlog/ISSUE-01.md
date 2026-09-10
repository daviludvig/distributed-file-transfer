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
- [ ] Every `main.c` and `web/main.go` opens with this header comment, verbatim:

      ```c
      /*
       * INE5418 - Distributed Computing - 2026/2
       * Assignment 1: Distributed File Transfer
       *
       * Davi Ludvig Longen Machado    (23100473)
       * Clara Rosa Oliveira Goncalves (22103511)
       * Julia Macedo de Castro        (23250860)
       */
      ```

      Note the ASCII spelling of "Goncalves" in source files to avoid encoding
      surprises in a C comment; `README.md` and the report use the correct
      "Gonçalves".

## Notes

Object files go to `build/`, never next to sources — it keeps `make clean`
honest and `.gitignore` short.

Do this one together, in a single sitting, before splitting the work. Layout
disagreements discovered on day four are expensive.
