"""Regression test for #13: SIGTERM must stop the receiver even while its
children are exiting. Starts its own receivers, so nothing else needs to run:
    python3 tests/test_shutdown.py [runs]

Each run opens 10 sessions, then kills the children and sends SIGTERM to the
parent at the same moment. With SA_RESTART on SIGCHLD, a SIGTERM that landed
while the SIGCHLD handler ran was swallowed: the restarted recvfrom blocked
again and the parent never looked at its stop flag (bb302db lost 11 of 30).
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uft_drive import *  # noqa: E402,F403
from harness import binary  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNS = int(sys.argv[1]) if len(sys.argv) > 1 else 20
BASE = 20000 + os.getpid() % 20000
lost = 0

for k in range(RUNS):
    d = tempfile.mkdtemp()
    port = BASE + k
    rx = subprocess.Popen([binary("receiver"), "-p", str(port), "-d", d],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.3)
    for i in range(10):
        Client(port).hello(f"s{i}.bin", os.urandom(100))
    kids = subprocess.run(["pgrep", "-P", str(rx.pid)], capture_output=True, text=True).stdout.split()
    for pid in kids:
        os.kill(int(pid), 15)
    rx.terminate()
    try:
        rx.wait(timeout=2)
    except subprocess.TimeoutExpired:
        lost += 1
        rx.kill()
        rx.wait()
    shutil.rmtree(d)

print(f"  [{'OK' if lost == 0 else 'FAIL'}]    SIGTERM stopped the receiver in {RUNS - lost}/{RUNS} runs")
sys.exit(1 if lost else 0)
