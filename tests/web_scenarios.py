"""#14 end to end: kill -STOP mid-transfer, polling during an upload, read-only dir."""
import sys, os, json, re, time, threading, signal, urllib.request
sys.path.insert(0, "tests")
from uft_drive import *
RP, WP, D, LOG = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3], sys.argv[4]
get = lambda: json.load(urllib.request.urlopen(f"http://localhost:{WP}/files"))["files"]

# 1) kill -STOP no filho no meio da transferencia
d = os.urandom(8 * 1024); c = Client(RP); c.hello("paused.bin", d)
for i in range(3): c.send(DATA, i, d[i*1024:(i+1)*1024]); c.recv()
child = int(re.search(r"session %08x forked as pid (\d+)" % c.sid, open(LOG).read()).group(1))
os.kill(child, signal.SIGSTOP)
f = [x for x in get() if x["name"] == "paused.bin"][0]
print(f"1) filho parado (SIGSTOP): {f['status']} bytes_received={f['bytes_received']} progress={f['progress']}")
os.kill(child, signal.SIGCONT)
for i in range(3, 8): c.send(DATA, i, d[i*1024:(i+1)*1024]); c.recv()
c.send(FIN, 8); c.recv()
print(f"   depois de SIGCONT e FIN: {[x['status'] for x in get() if x['name'] == 'paused.bin']}")

# 2) polling a cada 5 ms durante um upload de 20 MB
d = os.urandom(20 * 1024 * 1024); n = len(d) // 1024; seen = []; done = threading.Event()
def poll():
    while not done.is_set():
        seen.append([(x["status"], x.get("bytes_received")) for x in get() if x["name"] == "poll.bin"]); time.sleep(0.005)
th = threading.Thread(target=poll); th.start()
c = Client(RP); c.hello("poll.bin", d)
for i in range(n): c.send(DATA, i, d[i*1024:(i+1)*1024]); c.recv()
c.send(FIN, n); c.recv(); time.sleep(0.05); done.set(); th.join()
both = sum(1 for s in seen if len(s) > 1)
states = [s[0][0] for s in seen if s]
flips = sum(1 for a, b in zip(states, states[1:]) if a != b)
prog = [s[0][1] for s in seen if s and s[0][0] == "transferring"]
mono = all(a <= b for a, b in zip(prog, prog[1:]))
print(f"2) {len(seen)} consultas durante 20 MB | progresso monotonico: {mono} | "
      f"trocas de estado: {flips} ({states[0]} -> {states[-1]}) | as duas entradas juntas: {both}")
