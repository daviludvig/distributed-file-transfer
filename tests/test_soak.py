"""Soak test for #13: 200 uploads with the real sender, and the parent's open
descriptors and RSS must stay flat from first to last. Starts its own receiver:
    python3 tests/test_soak.py [uploads]

The uploads run back to back. Each finished child lingers for 8 s and still
counts towards MAX_SESSIONS, so the receiver answers SESSION_BUSY whenever 32
are still around; the sender waits and retries (#31), so every upload must
still complete. The parent is sampled every 25 uploads.
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from harness import binary  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UPLOADS = int(sys.argv[1]) if len(sys.argv) > 1 else 200
SAMPLE_EVERY = 25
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
    return out.split()

def parent_usage():
    fds = len(os.listdir(f"/proc/{rx.pid}/fd"))
    rss = next(int(l.split()[1]) for l in open(f"/proc/{rx.pid}/status") if l.startswith("VmRSS:"))
    return fds, rss

try:
    print(f"== {UPLOADS} uploads, back to back")
    failed, samples = 0, []
    for i in range(UPLOADS):
        path = f"{work}/f{i}.bin"
        with open(path, "wb") as f:
            f.write(os.urandom(3000))
        r = subprocess.run([binary("sender"), "127.0.0.1", path, "-p", str(PORT)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        failed += (r.returncode != 0)
        os.unlink(path)
        if (i + 1) % SAMPLE_EVERY == 0:
            samples.append(parent_usage())
    deadline = time.time() + 15
    while children() and time.time() < deadline:
        time.sleep(0.2)
    samples.append(parent_usage())
    print(f"      parent fds/RSS(kB) every {SAMPLE_EVERY} uploads, then at rest: {samples}")

    check(failed == 0, f"{UPLOADS - failed}/{UPLOADS} uploads completed")
    check(len(os.listdir(f"{work}/in")) == UPLOADS, f"{len(os.listdir(f'{work}/in'))} files stored")
    check(len({fds for fds, _ in samples}) == 1, f"parent fd count flat: {samples[0][0]}")
    growth = samples[-1][1] - samples[0][1]
    check(growth <= 64, f"parent RSS flat: {samples[0][1]} -> {samples[-1][1]} kB")
    zombies = subprocess.run(["ps", "-o", "stat=", "--ppid", str(rx.pid)],
                             capture_output=True, text=True).stdout.count("Z")
    check(zombies == 0 and not children(), "no children and no zombies left")
finally:
    for pid in children():
        os.kill(int(pid), 15)
    rx.terminate(); rx.wait()
    log.close()
    shutil.rmtree(work)

print(f"\n passed: {ok}  failed: {fail}")
sys.exit(1 if fail else 0)
