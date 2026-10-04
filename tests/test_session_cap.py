"""Acceptance test for the session cap (#13): 40 HELLOs against MAX_SESSIONS.

Starts its own receiver, so nothing else needs to be running:
    python3 tests/test_session_cap.py
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uft_drive import *  # noqa: E402,F403
from harness import binary  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAX_SESSIONS = 32                      # src/receiver/control.c
PORT = 20000 + os.getpid() % 20000
work = tempfile.mkdtemp()
os.mkdir(f"{work}/in")
log = open(f"{work}/receiver.log", "w")
rx = subprocess.Popen([binary("receiver"), "-p", str(PORT), "-d", f"{work}/in"],
                      stdout=log, stderr=subprocess.STDOUT)
time.sleep(0.5)

ok = fail = 0
def check(cond, what):
    global ok, fail
    cond = bool(cond)
    print(("  [OK]    " if cond else "  [FAIL]  ") + what); ok += cond; fail += (not cond)
def children():
    out = subprocess.run(["pgrep", "-P", str(rx.pid)], capture_output=True, text=True).stdout
    return [int(p) for p in out.split()]

try:
    print(f"== 40 senders, each with its own file, against a cap of {MAX_SESSIONS}")
    replies = [Client(PORT).hello(f"cap{i}.bin", os.urandom(100)) for i in range(40)]
    acks = [r for r in replies if r and r[1] == HELLO_ACK]
    errs = [r for r in replies if r and r[1] == ERR]
    check(len(acks) == MAX_SESSIONS, f"{len(acks)} HELLO_ACKs, expected {MAX_SESSIONS}")
    check(len(errs) == 40 - MAX_SESSIONS and all(err(r)[0] == 1 and r[2] == 0 for r in errs),
          f"{len(errs)} ERR 1 SESSION_BUSY from the control port (session_id 0)")
    check(len(children()) == MAX_SESSIONS, f"{len(children())} children running")
    check(rx.poll() is None, "the receiver is still running")

    print("== a session that ends frees its slot")
    os.kill(children()[0], 15)
    time.sleep(0.3)
    r = Client(PORT).hello("late.bin", os.urandom(100))
    check(r and r[1] == HELLO_ACK, "the next HELLO is accepted")
    r = Client(PORT).hello("later.bin", os.urandom(100))
    check(r and r[1] == ERR and err(r)[0] == 1, "and the one after it is refused again")
finally:
    for pid in children():
        os.kill(pid, 15)
    rx.terminate(); rx.wait()
    log.close()
    shutil.rmtree(work)

print(f"\n passed: {ok}  failed: {fail}")
sys.exit(1 if fail else 0)
