"""End-to-end test of the web server (#14): GET /files while uploads run.

Starts its own receiver and fileserver on free ports:
    python3 tests/test_web.py
Needs build/fileserver (make web).
"""
import json, os, re, signal, sys, threading, time, urllib.request
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uft_drive import *  # noqa: E402,F403
from harness import Checks, FileServer, Receiver  # noqa: E402

check = Checks()

with Receiver() as rx, FileServer(rx.dir) as web:
    def files():
        url = f"http://127.0.0.1:{web.port}/files"
        return json.load(urllib.request.urlopen(url))["files"]

    def entry(name):
        return [f for f in files() if f["name"] == name]

    print("== a paused upload is listed as transferring, with its progress")
    d = os.urandom(8 * 1024)
    c = Client(rx.port)
    c.hello("paused.bin", d)
    for i in range(3):
        c.send(DATA, i, d[i*1024:(i+1)*1024]); c.recv()
    child = int(re.search(r"session %08x forked as pid (\d+)" % c.sid,
                          open(rx.log).read()).group(1))
    os.kill(child, signal.SIGSTOP)
    f = entry("paused.bin")
    check(len(f) == 1 and f[0]["status"] == "transferring" and
          f[0]["bytes_received"] == 3072 and f[0]["progress"] == 0.375,
          f"child stopped after 3 of 8 blocks: {f}")
    os.kill(child, signal.SIGCONT)
    for i in range(3, 8):
        c.send(DATA, i, d[i*1024:(i+1)*1024]); c.recv()
    c.send(FIN, 8); c.recv()
    f = entry("paused.bin")
    check(len(f) == 1 and f[0]["status"] == "available" and "progress" not in f[0],
          "after FIN: available, without progress fields")

    print("== polling every 5 ms during a 20 MB upload")
    d = os.urandom(20 * 1024 * 1024)
    n = len(d) // 1024
    seen, done = [], threading.Event()

    def poll():
        while not done.is_set():
            seen.append([(x["status"], x.get("bytes_received")) for x in entry("poll.bin")])
            time.sleep(0.005)

    th = threading.Thread(target=poll)
    th.start()
    c = Client(rx.port)
    c.hello("poll.bin", d)
    for i in range(n):
        c.send(DATA, i, d[i*1024:(i+1)*1024]); c.recv()
    c.send(FIN, n); c.recv()
    time.sleep(0.05)
    done.set(); th.join()

    states = [s[0][0] for s in seen if s]
    flips = sum(1 for a, b in zip(states, states[1:]) if a != b)
    progress = [s[0][1] for s in seen if s and s[0][0] == "transferring"]
    print(f"      {len(seen)} polls, states {states[0]} -> {states[-1]}")
    check(states and states[0] == "transferring" and states[-1] == "available" and flips == 1,
          f"exactly one change of state, transferring -> available ({flips})")
    check(all(a <= b for a, b in zip(progress, progress[1:])), "progress never goes back")
    check(not any(len(s) > 1 for s in seen), "never listed twice (as .part and as the final file)")

check.finish()
