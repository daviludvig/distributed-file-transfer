"""#10: kill -9 the session child mid-upload, many times, and check that the
.meta never claims more than the .part holds.

Starts its own receiver on a free port:
    python3 tests/test_crash_meta.py [runs]
or runs against one already running:
    python3 tests/test_crash_meta.py <port> <dir> <receiver-log> [runs]
"""
import atexit, sys, os, re, time, random, signal, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uft_drive import *
from harness import Receiver

if len(sys.argv) > 3:
    PORT, D, LOG = int(sys.argv[1]), sys.argv[2], sys.argv[3]
    RUNS = int(sys.argv[4]) if len(sys.argv) > 4 else 20
else:
    rx = Receiver()
    atexit.register(rx.stop)
    PORT, D, LOG = rx.port, rx.dir, rx.log
    RUNS = int(sys.argv[1]) if len(sys.argv) > 1 else 20
BLOCKS = 2048
ok = 0
for run in range(1, RUNS + 1):
    data = os.urandom(BLOCKS * 1024)
    stop = random.randint(300, BLOCKS - 100)
    c = Client(PORT)
    c.hello(f"crash{run}.bin", data)
    for i in range(stop):
        c.send(DATA, i, data[i*1024:(i+1)*1024]); c.recv()
    child = int(re.search(r"session %08x forked as pid (\d+)" % c.sid, open(LOG).read()).group(1))
    os.kill(child, signal.SIGKILL)
    time.sleep(0.05)

    base = f"{D}/.crash{run}.bin.{zlib.crc32(data) & 0xffffffff:08x}"
    kv = dict(l.split("=", 1) for l in open(base + ".meta").read().splitlines())
    committed, part = int(kv["blocks_committed"]), os.path.getsize(base + ".part")
    good = committed * 1024 <= part and committed % 256 == 0 and committed <= stop
    ok += good
    print(f"  run {run:2}: killed after {stop:4} blocks | committed={committed:4} "
          f"| .part={part // 1024:4} blocks | {'OK' if good else 'FAIL'}")
print(f"\n passed: {ok}/{RUNS}")
sys.exit(ok != RUNS)
