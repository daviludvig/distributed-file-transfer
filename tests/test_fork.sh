#!/usr/bin/env bash
# Process model of the receiver (#5, #13): clean exit on SIGINT/SIGTERM, the
# port free again at once, one child per session on its own ephemeral port,
# no zombies, and no descriptor leak in the parent.
# usage: bash tests/test_fork.sh
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
RECEIVER="$ROOT/build/receiver"
SENDER="$ROOT/build/sender"
for b in "$RECEIVER" "$SENDER"; do
    [ -x "$b" ] || { echo "FAIL  $b is missing, run make first"; exit 2; }
done

D=$(mktemp -d)
RPID=""
cleanup() {
    if [ -n "$RPID" ]; then
        pkill -P "$RPID" 2>/dev/null   # children first, while they are still ours
        kill "$RPID" 2>/dev/null
    fi
    rm -rf "$D"
}
trap cleanup EXIT
echo "test content" > "$D/test.txt"
P="${PORT:-$((20000 + RANDOM % 20000))}"
pass=0; fail=0
ok() { echo "  [OK]    $1"; pass=$((pass+1)); }
no() { echo "  [FAIL]  $1"; fail=$((fail+1)); }

echo "== SIGINT: exit code 0"
"$RECEIVER" -p "$P" -d "$D" >/dev/null 2>&1 & RPID=$!
sleep 0.5; kill -INT $RPID; wait $RPID; rc=$?
[ $rc -eq 0 ] && ok "exit code 0" || no "exit code $rc, want 0"

echo "== the port is free again at once"
"$RECEIVER" -p "$P" -d "$D" >/dev/null 2>&1 & RPID=$!
sleep 0.5
kill -0 $RPID 2>/dev/null && ok "a new receiver binds the same port" || no "the port stayed taken"

echo "== SIGTERM: exit code 0"
kill -TERM $RPID; wait $RPID; rc=$?
[ $rc -eq 0 ] && ok "exit code 0" || no "exit code $rc, want 0"

echo "== three concurrent senders"
"$RECEIVER" -p "$P" -d "$D" >"$D/r.log" 2>&1 & RPID=$!
sleep 0.5
for f in a b c; do cp "$D/test.txt" "$D/$f.txt"; "$SENDER" 127.0.0.1 "$D/$f.txt" -p "$P" >/dev/null 2>&1 & done
sleep 0.6
sessions=$(grep -c "forked as pid" "$D/r.log")
[ "$sessions" -eq 3 ] && ok "3 sessions forked" || no "$sessions sessions forked, want 3"
ports=$(grep -o "on port [0-9]*" "$D/r.log" | sort -u | wc -l)
[ "$ports" -eq 3 ] && ok "3 distinct ephemeral ports" || no "$ports distinct ports, want 3"
sleep 0.4

echo "== zombies"
z=$(ps -o stat= --ppid $RPID 2>/dev/null | grep -c Z)
[ "$z" -eq 0 ] && ok "no zombie children" || no "$z zombies"

echo "== descriptor leak: 25 sessions"
# 25, not more: finished children linger 8 s and still count towards the
# limit of 32 sessions. Past it the sender backs off and retries (#31), which
# would only make this test slow.
before=$(ls /proc/$RPID/fd 2>/dev/null | wc -l)
refused=0
for i in $(seq 25); do
    "$SENDER" 127.0.0.1 "$D/test.txt" -p "$P" >/dev/null 2>&1 || refused=$((refused+1))
done
sleep 0.3
after=$(ls /proc/$RPID/fd 2>/dev/null | wc -l)
[ "$refused" -eq 0 ] && ok "25 uploads completed" || no "$refused of 25 uploads failed"
[ "$before" -eq "$after" ] && ok "parent descriptors stable ($before)" || no "parent descriptors $before -> $after"

echo
echo " passed: $pass  failed: $fail"
[ $fail -eq 0 ]
