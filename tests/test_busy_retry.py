"""The sender retries on SESSION_BUSY (#31) and gives up on anything else.

Starts its own receivers and a fake one; nothing else needs to run:
    python3 tests/test_busy_retry.py
"""
import os, signal, socket, struct, subprocess, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uft_drive import *  # noqa: E402,F403
from harness import Checks, Receiver, binary, free_port  # noqa: E402

check = Checks()
SENDER = binary("sender")
work = tempfile.mkdtemp(prefix="uft-test.")


def send(path, port, env=None):
    """Starts the C sender in the background; returns the Popen."""
    return subprocess.Popen([SENDER, "127.0.0.1", path, "-p", str(port)],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            env=dict(os.environ, **(env or {})))


def write(name, data):
    path = os.path.join(work, name)
    with open(path, "wb") as f:
        f.write(data)
    return path


try:
    print("== receiver at its session limit: the sender waits for a free slot")
    with Receiver() as rx:
        held = [Client(rx.port) for _ in range(32)]
        for i, c in enumerate(held):
            c.hello(f"hold{i}.bin", os.urandom(100))
        data = os.urandom(5000)
        p = send(write("late.bin", data), rx.port)
        time.sleep(2)
        os.kill(rx.children()[0], signal.SIGKILL)       # one slot frees up
        out, _ = p.communicate(timeout=60)
        check(p.returncode == 0, f"sender exit {p.returncode}, want 0")
        check("receiver busy" in out and "retrying in" in out, "it was told busy and retried")
        check(open(os.path.join(rx.dir, "late.bin"), "rb").read() == data, "late.bin stored intact")

    print("== same file held by another host: the sender waits for the lock")
    with Receiver() as rx:
        data = os.urandom(5000)
        holder = Client(rx.port)
        holder.s.bind(("127.0.0.2", 0))
        holder.hello("shared.bin", data)
        holder.send(DATA, 0, data[:1024]); holder.recv()
        p = send(write("shared.bin", data), rx.port)
        time.sleep(2)
        for i in range(1, 5):                            # the holder finishes
            holder.send(DATA, i, data[i*1024:(i+1)*1024]); holder.recv()
        holder.send(FIN, 5); holder.recv()
        out, _ = p.communicate(timeout=60)
        check(p.returncode == 0, f"sender exit {p.returncode}, want 0")
        check("receiver busy" in out, "it was told busy first")
        stored = sorted(f for f in os.listdir(rx.dir) if f.startswith("shared"))
        check(stored == ["shared (1).bin", "shared.bin"] and
              all(open(os.path.join(rx.dir, f), "rb").read() == data for f in stored),
              f"both uploads stored intact: {stored}")

    print("== any other ERR ends the sender at once (fake receiver answers ERR 6)")
    fake = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    fake.bind(("127.0.0.1", 0))
    port = fake.getsockname()[1]

    def refuse():
        dgram, addr = fake.recvfrom(2048)
        msg = b"bad request"
        fake.sendto(pack(ERR, 0, 0, struct.pack(">HH", 6, len(msg)) + msg), addr)

    threading.Thread(target=refuse, daemon=True).start()
    t0 = time.monotonic()
    p = send(write("refused.bin", b"x" * 100), port)
    out, _ = p.communicate(timeout=30)
    took = time.monotonic() - t0
    check(p.returncode == 11 and took < 3, f"exit {p.returncode} after {took:.1f}s, want 11 at once")
    check("receiver busy" not in out, "not treated as busy")
    fake.close()

    print("== a receiver that stays busy: the sender gives up with exit 11")
    with Receiver() as rx:
        held = [Client(rx.port) for _ in range(32)]
        for i, c in enumerate(held):
            c.hello(f"hold{i}.bin", os.urandom(100))
        t0 = time.monotonic()
        p = send(write("never.bin", b"y" * 100), rx.port)
        out, _ = p.communicate(timeout=90)
        took = time.monotonic() - t0
        check(p.returncode == 11 and 20 < took < 45,
              f"exit {p.returncode} after {took:.0f}s, want 11 after about 30 s")
        check("still busy after 10 attempts" in out, "the last message says why")
finally:
    subprocess.run(["rm", "-rf", work])

check.finish()
