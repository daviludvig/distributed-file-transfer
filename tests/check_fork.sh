#!/usr/bin/env bash
# Verificacao da issue #5: fork por sessao, portas efemeras, desligamento limpo.
set -u
cd "$(git rev-parse --show-toplevel)"
D=$(mktemp -d); trap 'rm -rf "$D"' EXIT
echo "conteudo de teste" > "$D/test.txt"
P=9${RANDOM:0:3}; P=$((P % 60000 + 3000))
pass=0; fail=0
ok(){ echo "  [OK]   $1"; pass=$((pass+1)); }
no(){ echo "  [FALHA] $1"; fail=$((fail+1)); }

echo "=== 1. SIGINT sai com codigo 0 ==="
./build/receiver -p $P -d "$D" >/dev/null 2>&1 & RPID=$!
sleep 0.5; kill -INT $RPID; wait $RPID; rc=$?
[ $rc -eq 0 ] && ok "exit code 0" || no "exit code $rc (esperado 0)"

echo "=== 2. porta liberada imediatamente ==="
./build/receiver -p $P -d "$D" >/dev/null 2>&1 & RPID=$!
sleep 0.5
kill -0 $RPID 2>/dev/null && ok "rebind na mesma porta funcionou" || no "porta ficou presa"

echo "=== 3. SIGTERM tambem sai limpo ==="
kill -TERM $RPID; wait $RPID; rc=$?
[ $rc -eq 0 ] && ok "exit code 0" || no "exit code $rc"

echo "=== 4. fork: 3 clientes concorrentes ==="
./build/receiver -p $P -d "$D" >"$D/r.log" 2>&1 & RPID=$!
sleep 0.5
for f in a b c; do cp "$D/test.txt" "$D/$f.txt"; ./build/sender 127.0.0.1 "$D/$f.txt" -p $P >/dev/null 2>&1 & done
sleep 0.6
kids=$(pgrep -P $RPID 2>/dev/null | wc -l)
ports=$(grep -c "forked as pid" "$D/r.log")
[ "$ports" -eq 3 ] && ok "3 sessoes forkadas" || no "$ports sessoes forkadas (esperado 3)"
dports=$(grep -o "on port [0-9]*" "$D/r.log" | sort -u | wc -l)
[ "$dports" -eq 3 ] && ok "3 portas efemeras distintas" || no "$dports portas distintas"
sleep 0.4

echo "=== 5. zumbis ==="
z=$(ps -o stat= -C receiver 2>/dev/null | grep -c Z)
[ "$z" -eq 0 ] && ok "nenhum zumbi" || no "$z zumbis"

echo "=== 6. vazamento de descritor: 50 sessoes ==="
before=$(ls /proc/$RPID/fd 2>/dev/null | wc -l)
for i in $(seq 50); do ./build/sender 127.0.0.1 "$D/test.txt" -p $P >/dev/null 2>&1; done
sleep 0.3
after=$(ls /proc/$RPID/fd 2>/dev/null | wc -l)
[ "$before" -eq "$after" ] && ok "fds estaveis ($before)" || no "fds $before -> $after"
kill -INT $RPID 2>/dev/null; wait $RPID 2>/dev/null

echo
echo "================================"
echo " aprovados: $pass   falhas: $fail"
echo "================================"
[ $fail -eq 0 ]
