#!/usr/bin/env bash
# Quick tests for the sender program.  
# Test harness (not product code): acceptance checks for the sender (#6, #7).
# usage: tests/check_sender.sh [quick|full]
#   quick (default): sizes, corruption, usage/exit codes   (~1 min)
#   full: also loss (sender and receiver), receiver killed, valgrind (~6 min)
# chmod +x tests/check_sender.sh
# make clean && make
# tests/check_sender.sh            
# tests/check_sender.sh full       
# tests/check_sender.sh full 2>&1 | tee /tmp/sender-evidence.txt

set -u

MODE="${1:-quick}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SENDER="$ROOT/build/sender"
RECEIVER="$ROOT/build/receiver"
WORK="$(mktemp -d /tmp/uft-check.XXXXXX)"
IN="$WORK/in"        # receiver directory
SRC="$WORK/src"      # source files
mkdir -p "$IN" "$SRC"

PASS=0; FAIL=0
RPID=""

ok()   { echo "PASS  $1"; PASS=$((PASS+1)); }
bad()  { echo "FAIL  $1"; FAIL=$((FAIL+1)); }

start_receiver() {   # $1 = optional env assignments, e.g. UFT_DROP_RATE=0.3
    stop_receiver
    env $1 "$RECEIVER" -d "$IN" > "$WORK/receiver.log" 2>&1 &
    RPID=$!
    sleep 0.5
}
stop_receiver() {
    if [ -n "$RPID" ]; then kill "$RPID" 2>/dev/null; wait "$RPID" 2>/dev/null; fi
    pkill -P "$RPID" 2>/dev/null   # children of that receiver
    RPID=""
}
cleanup() { stop_receiver; pkill -x receiver 2>/dev/null; rm -rf "$WORK"; }
trap cleanup EXIT

make_file() {        # $1 = name, $2 = size in bytes
    head -c "$2" /dev/urandom > "$SRC/$1"
}

# transfer NAME [ENV...]: send SRC/NAME, expect exit 0 and identical bytes
check_transfer() {
    local name="$1"; shift
    rm -f "$IN/$name"
    env "$@" "$SENDER" 127.0.0.1 "$SRC/$name" > "$WORK/sender.log" 2>&1
    local rc=$?
    if [ $rc -ne 0 ]; then bad "$name: sender exit $rc (want 0)"; return; fi
    if [ ! -f "$IN/$name" ]; then bad "$name: not found in receiver dir"; return; fi
    if cmp -s "$SRC/$name" "$IN/$name"; then ok "$name: identical"
    else bad "$name: content differs"; fi
}

# expect_exit CODE DESCRIPTION CMD...
expect_exit() {
    local want="$1" desc="$2"; shift 2
    "$@" > /dev/null 2>&1
    local rc=$?
    if [ $rc -eq $want ]; then ok "$desc (exit $rc)"
    else bad "$desc: exit $rc, want $want"; fi
}

[ -x "$SENDER" ] && [ -x "$RECEIVER" ] || { echo "build first: make"; exit 2; }

echo "== exit codes (no receiver needed) =="
expect_exit 2  "no arguments"            "$SENDER"
expect_exit 3  "file not found"          "$SENDER" 127.0.0.1 /nonexistent/file
expect_exit 5  "directory, not a file"   "$SENDER" 127.0.0.1 /tmp
expect_exit 2  "bad -p value"            "$SENDER" 127.0.0.1 /etc/hostname -p abc
if [ "$(id -u)" -ne 0 ]; then
    touch "$SRC/noread"; chmod 000 "$SRC/noread"
    expect_exit 4 "permission denied" "$SENDER" 127.0.0.1 "$SRC/noread"
else
    echo "SKIP  permission denied (running as root)"
fi

echo "== sizes around the block boundary =="
for size in 0 1 1023 1024 1025 10485760; do make_file "f$size.bin" "$size"; done
start_receiver ""
for size in 0 1 1023 1024 1025 10485760; do check_transfer "f$size.bin"; done

echo "== corruption: UFT_CORRUPT_RATE=0.1 =="
make_file corrupt.bin 204800
check_transfer corrupt.bin UFT_CORRUPT_RATE=0.1

if [ "$MODE" = "full" ]; then
    echo "== loss on the sender: UFT_DROP_RATE=0.3 (slow: 500 ms per loss) =="
    make_file lossy.bin 204800
    check_transfer lossy.bin UFT_DROP_RATE=0.3
    grep -q "retransmissions" "$WORK/sender.log" && \
        echo "      $(grep -o '[0-9]* retransmissions' "$WORK/sender.log" | tail -1)"

    echo "== loss on the receiver (ACKs dropped), needs #8 =="
    make_file ackloss.bin 102400
    start_receiver "UFT_DROP_RATE=0.3"
    check_transfer ackloss.bin
    start_receiver ""

    echo "== receiver killed mid-transfer: sender must exit 10 =="
    make_file big.bin 52428800 # 10485760
    "$SENDER" 127.0.0.1 "$SRC/big.bin" > "$WORK/sender.log" 2>&1 &
    SPID=$!
    sleep 1
    pkill -9 -x receiver
    START=$SECONDS
    wait $SPID; rc=$?
    ELAPSED=$((SECONDS - START))
    if [ $rc -eq 10 ]; then ok "exit 10 after ${ELAPSED}s (expect ~31)"
    else bad "exit $rc, want 10"; fi
    grep -q "resumable" "$WORK/sender.log" && ok "resume hint printed" \
        || bad "resume hint missing"

    echo "== valgrind: no leaks, small heap =="
    if command -v valgrind > /dev/null; then
        make_file vg.bin 1048576
        start_receiver ""
        valgrind --leak-check=full --error-exitcode=99 "$SENDER" \
            127.0.0.1 "$SRC/vg.bin" > "$WORK/vg.log" 2>&1
        rc=$?
        if [ $rc -eq 0 ]; then ok "valgrind clean"
        else bad "valgrind exit $rc (see below)"; tail -15 "$WORK/vg.log"; fi
        grep "total heap usage" "$WORK/vg.log"
    else
        echo "SKIP  valgrind not installed"
    fi
fi

echo
echo "result: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]