#!/usr/bin/env bash
# Runs every test in tests/, found by its name, so a new test is picked up as
# soon as the file exists, with no list to update:
#
#   tests/test_*.c          C unit test; the Makefile builds it as build/test_*
#   tests/test_*.sh  .py    end-to-end test
#   tests/slow_*.sh  .py    end-to-end test too long for every run (--all only)
#   web/*_test.go           Go tests of the web server (go test)
#
# A test must start whatever it needs on free ports, clean up after itself
# (processes and temporary files), and exit non-zero on failure. Helpers
# that are not tests (uft_drive.py, harness.py, junk.py, upload_time.py) do
# not start with test_ or slow_, so they are never run.
#
# usage: tests/run.sh [--all] [--list] [PATTERN]
#   --all     also run the slow_* tests
#   --list    print the tests that would run, and stop
#   PATTERN   run only the tests whose name contains it
# `make test` runs tests/run.sh.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

ALL=0; LIST=0; PATTERN=""
for arg in "$@"; do
    case "$arg" in
        --all)  ALL=1 ;;
        --list) LIST=1 ;;
        -h|--help) sed -n '2,20p' "$0"; exit 0 ;;
        *)      PATTERN="$arg" ;;
    esac
done

# name<TAB>command, one line per test.
discover() {
    local f name
    for f in tests/test_*.c; do
        [ -e "$f" ] || continue
        name=$(basename "$f" .c)
        printf '%s\t%s\n' "$name" "build/$name"
    done
    for f in tests/test_*.sh tests/test_*.py; do
        [ -e "$f" ] || continue
        case "$f" in *.sh) printf '%s\t%s\n' "$(basename "$f")" "bash $f" ;;
                     *.py) printf '%s\t%s\n' "$(basename "$f")" "python3 $f" ;; esac
    done
    if ls web/*_test.go >/dev/null 2>&1; then
        printf '%s\t%s\n' "web (go test)" "go_test"
    fi
    if [ $ALL -eq 1 ]; then
        for f in tests/slow_*.sh tests/slow_*.py; do
            [ -e "$f" ] || continue
            case "$f" in *.sh) printf '%s\t%s\n' "$(basename "$f")" "bash $f" ;;
                         *.py) printf '%s\t%s\n' "$(basename "$f")" "python3 $f" ;; esac
        done
    fi
}

go_test() {
    local go
    go=$(command -v go || ls /snap/bin/go /usr/local/go/bin/go 2>/dev/null | head -1)
    [ -n "$go" ] || { echo "FAIL  go is not installed"; return 2; }
    (cd web && "$go" test ./...)
}

TESTS=$(discover | { if [ -n "$PATTERN" ]; then grep -F -- "$PATTERN"; else cat; fi; })
if [ -z "$TESTS" ]; then echo "no test matches '$PATTERN'"; exit 1; fi
if [ $LIST -eq 1 ]; then echo "$TESTS" | cut -f1; exit 0; fi

echo "== build"
make -s all unit-bin || { echo "FAIL  make"; exit 1; }
make -s web 2>/dev/null || echo "      make web failed (is Go installed?); test_web.py will fail"

# What already exists before the run is not ours to blame or clean.
ours() { pgrep -f "^$ROOT/build/(receiver|sender|fileserver)( |$)" | sort; }
temps() { ls -d /tmp/tmp.* /tmp/uft-* /tmp/test_* 2>/dev/null | sort; }
procs_before=$(ours)
temps_before=$(temps)

LOGS="$(mktemp -d /tmp/uft-run.XXXXXX)"
pass=0; fail=0; failed=""
start_all=$SECONDS
echo "== tests (logs in $LOGS)"
while IFS=$'\t' read -r name cmd; do
    log="$LOGS/$(echo "$name" | tr ' /()' '____').log"
    t0=$SECONDS
    if [ "$cmd" = "go_test" ]; then
        go_test > "$log" 2>&1
    else
        timeout 900 $cmd > "$log" 2>&1
    fi
    rc=$?
    dt=$((SECONDS - t0))
    if [ $rc -eq 0 ]; then
        printf 'PASS  %-28s %4ds\n' "$name" "$dt"; pass=$((pass+1))
    else
        printf 'FAIL  %-28s %4ds  (exit %d, last lines below)\n' "$name" "$dt" "$rc"
        tail -15 "$log" | sed 's/^/      | /'
        fail=$((fail+1)); failed="$failed $name"
    fi
done <<< "$TESTS"

# Leftovers. Children that finished a transfer linger up to 8 s repeating
# their final reply, so give them that long before calling them leaks.
for _ in $(seq 20); do
    [ -z "$(comm -13 <(echo "$procs_before") <(ours))" ] && break
    sleep 0.5
done
left_procs=$(comm -13 <(echo "$procs_before") <(ours) | tr '\n' ' ')
left_temps=$(comm -13 <(echo "$temps_before") <(temps) | grep -v "^$LOGS" | tr '\n' ' ')
if [ -n "$left_procs" ]; then
    echo "FAIL  processes left behind: $left_procs"; fail=$((fail+1)); failed="$failed leftovers"
fi
if [ -n "$left_temps" ]; then
    echo "FAIL  temporary files left behind: $left_temps"; fail=$((fail+1)); failed="$failed leftovers"
fi

echo
echo "result: $pass passed, $fail failed, $((SECONDS - start_all)) s"
if [ $fail -eq 0 ]; then
    rm -rf "$LOGS"
    exit 0
fi
echo "failed:$failed (logs kept in $LOGS)"
exit 1
