#!/usr/bin/env bash
# Acceptance test for #11: kill -9 the sender three times
# during one upload, restart it each time, and check that every restart
# picks up near where the last one died and the result is byte-identical.
#
# usage: bash tests/test_resume.sh               500 MB, the issue's size
#        SIZE_MB=50 bash tests/test_resume.sh    quicker
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SENDER="$ROOT/build/sender"
RECEIVER="$ROOT/build/receiver"
SIZE_MB="${SIZE_MB:-500}"
PORT="${PORT:-$((20000 + RANDOM % 20000))}"
BLOCK=1024
CHECKPOINT=256   # UFT_META_CHECKPOINT in src/common/protocol.h

for b in "$SENDER" "$RECEIVER"; do
    [ -x "$b" ] || { echo "FAIL  $b is missing, run make first"; exit 1; }
done

W="$(mktemp -d)"
mkdir -p "$W/in" "$W/a" "$W/b"
RPID=""
cleanup() {
    if [ -n "$RPID" ]; then
        pkill -P "$RPID" 2>/dev/null   # children still idle after their sender died
        kill "$RPID" 2>/dev/null
    fi
    rm -rf "$W"
}
trap cleanup EXIT

PASS=0; FAIL=0
ok()  { echo "PASS  $1"; PASS=$((PASS+1)); }
bad() { echo "FAIL  $1"; FAIL=$((FAIL+1)); }

size_of()    { stat -c %s "$1" 2>/dev/null || echo 0; }
resume_of()  { grep -o 'resume_from=[0-9]*' "$1" | head -1 | cut -d= -f2; }
session_of() { grep -o 'session=[0-9a-f]*' "$1" | head -1 | cut -d= -f2; }
crc_of() {
    python3 -c 'import sys, zlib
c = 0
with open(sys.argv[1], "rb") as f:
    while b := f.read(1 << 20): c = zlib.crc32(b, c)
print("%08x" % c)' "$1"
}

# Runs the sender on $1 and kill -9s it once the .part $2 holds $3 bytes.
# Every sample of the .part size is compared with the previous one: a resume
# must never truncate or restart the .part from zero.
SHRUNK=0
send_and_kill() {
    local src=$1 part=$2 target=$3 log=$4
    "$SENDER" 127.0.0.1 "$src" -p "$PORT" > "$log" 2>&1 &
    local pid=$! last now
    last=$(size_of "$part")
    while now=$(size_of "$part"); [ "$now" -lt "$target" ]; do
        [ "$now" -lt "$last" ] && SHRUNK=1
        last=$now
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.05
    done
    kill -9 "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    sleep 0.2   # let the orphaned child finish the block it was writing
}

# A restart must resume above 0, at or below what is on disk, and re-send
# at most one checkpoint interval.
check_resume() {
    local log=$1 disk=$2 from
    from=$(resume_of "$log")
    if [ -n "$from" ] && [ "$from" -gt 0 ] && [ "$from" -le "$disk" ] &&
       [ $((disk - from)) -le $CHECKPOINT ]; then
        ok "resume_from=$from with $disk blocks on disk ($((disk - from)) re-sent)"
    else
        bad "resume_from=${from:-none} with $disk blocks on disk"
    fi
}

SIZE=$((SIZE_MB * 1048576))
TOTAL=$(( (SIZE + BLOCK - 1) / BLOCK ))
head -c "$SIZE" /dev/urandom > "$W/a/x.bin"
head -c 3000000 /dev/urandom > "$W/b/x.bin"     # same name, other content
A_PART="$W/in/.x.bin.$(crc_of "$W/a/x.bin").part"

"$RECEIVER" -p "$PORT" -d "$W/in" > "$W/receiver.log" 2>&1 &
RPID=$!
sleep 0.5

echo "== kill -9 the sender at ~25%, ~50% and ~75% of $SIZE_MB MB"
disk=0
for pct in 25 50 75; do
    send_and_kill "$W/a/x.bin" "$A_PART" $((SIZE * pct / 100)) "$W/run$pct.log"
    if [ $pct -eq 25 ]; then
        [ "$(resume_of "$W/run25.log")" = 0 ] && ok "first run starts at block 0" \
                                              || bad "first run did not start at 0"
    else
        check_resume "$W/run$pct.log" "$disk"
    fi
    disk=$(( $(size_of "$A_PART") / BLOCK ))
    echo "      killed at block $disk/$TOTAL"
done

echo "== another x.bin, uploaded in full while the first is interrupted"
if "$SENDER" 127.0.0.1 "$W/b/x.bin" -p "$PORT" > "$W/b.log" 2>&1 &&
   cmp -s "$W/b/x.bin" "$W/in/x.bin"; then
    ok "different content under the same name: stored"
else
    bad "different content under the same name failed"
fi
[ "$(size_of "$A_PART")" -ge $((disk * BLOCK)) ] && ok "the first .part was left alone" \
                                                 || bad "the first .part was touched"

echo "== final restart, runs to the end"
if "$SENDER" 127.0.0.1 "$W/a/x.bin" -p "$PORT" > "$W/final.log" 2>&1; then
    ok "sender exit 0"
else
    bad "sender exit $?"
fi
check_resume "$W/final.log" "$disk"
# The other x.bin already took the name, so this one is published beside it
# instead of replacing it (#9).
cmp -s "$W/a/x.bin" "$W/in/x (1).bin" && ok "byte-identical to the source, stored as x (1).bin" \
                                  || bad "stored file differs from the source"

# The last child logs how much it wrote: exactly the blocks after resume_from.
from=$(resume_of "$W/final.log")
written=$(grep "session $(session_of "$W/final.log"): .* blocks written" "$W/receiver.log" |
          grep -o '[0-9]* blocks written' | cut -d' ' -f1)
[ "$written" = $((TOTAL - from)) ] && ok "last session wrote $written blocks, only what was missing" \
                                   || bad "last session wrote ${written:-?} blocks, expected $((TOTAL - from))"

# Each of the three restarts stops the idle child of the killed sender (#12).
stopped=$(grep -c "restarted the upload of x.bin" "$W/receiver.log")
[ "$stopped" = 3 ] && ok "each restart stopped the previous child (3)" \
                   || bad "previous children stopped: $stopped, expected 3"

[ $SHRUNK -eq 0 ] && ok "the .part never shrank" || bad "the .part shrank during a restart"
cmp -s "$W/b/x.bin" "$W/in/x.bin" && ok "the other x.bin is still intact" \
                                 || bad "the other x.bin was replaced or damaged"
left=$(ls -A "$W/in" | grep -v -e '^x.bin$' -e '^x (1).bin$')
[ -z "$left" ] && ok "no .part or .meta left behind" || bad "left behind: $left"

echo
echo "result: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
