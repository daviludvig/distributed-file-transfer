#!/usr/bin/env bash
# The assignment's size limit end to end: one 1 GiB upload with the real
# sender, byte-identical on arrival, and how long it took. Slow, and needs
# about 2 GB of temporary space, so run.sh only runs it with --all.
# usage: bash tests/slow_1gb.sh
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SENDER="$ROOT/build/sender"
RECEIVER="$ROOT/build/receiver"
PORT="${PORT:-$((20000 + RANDOM % 20000))}"
SIZE=1073741824   # 1 GiB, the largest file the sender accepts

for b in "$SENDER" "$RECEIVER"; do
    [ -x "$b" ] || { echo "FAIL  $b is missing, run make first"; exit 2; }
done

W="$(mktemp -d)"
mkdir -p "$W/in"
RPID=""
cleanup() {
    if [ -n "$RPID" ]; then pkill -P "$RPID" 2>/dev/null; kill "$RPID" 2>/dev/null; fi
    rm -rf "$W"
}
trap cleanup EXIT

head -c "$SIZE" /dev/urandom > "$W/1gb.bin"
"$RECEIVER" -p "$PORT" -d "$W/in" > "$W/receiver.log" 2>&1 &
RPID=$!
sleep 0.5

start=$(date +%s%N)
"$SENDER" 127.0.0.1 "$W/1gb.bin" -p "$PORT" > "$W/sender.log" 2>&1
rc=$?
ms=$(( ($(date +%s%N) - start) / 1000000 ))

fail=0
if [ $rc -eq 0 ]; then echo "PASS  sender exit 0"; else echo "FAIL  sender exit $rc"; fail=1; fi
if cmp -s "$W/1gb.bin" "$W/in/1gb.bin"; then
    echo "PASS  1 GiB byte-identical"
else
    echo "FAIL  stored file differs or is missing"; fail=1
fi
echo "      $((ms / 1000)).$(printf '%03d' $((ms % 1000))) s, $(( SIZE / 1048576 * 1000 / (ms > 0 ? ms : 1) )) MB/s"
exit $fail
