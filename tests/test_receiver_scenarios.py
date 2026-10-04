"""End-to-end checks of the receiver child, driven by tests/uft_drive.py.

Starts its own receiver on a free port:
    python3 tests/test_receiver_scenarios.py
or runs against one already running (its directory must start empty):
    python3 tests/test_receiver_scenarios.py 9100 /tmp/uft-in tests/assets

Covers #18 build-order steps 7-9 plus the proposed ERR/linger contract.
Exits non-zero if any check fails.
"""
import atexit, hashlib, os, struct, sys, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uft_drive import *  # noqa: E402,F403
from harness import Receiver  # noqa: E402

if len(sys.argv) > 1:
    PORT, D, SRC = int(sys.argv[1]), sys.argv[2], sys.argv[3]
else:
    rx = Receiver()
    atexit.register(rx.stop)
    PORT, D = rx.port, rx.dir
    SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "assets")
ok = fail = 0
def check(cond, what):
    global ok, fail
    cond = bool(cond)
    print(("  [OK]    " if cond else "  [FAIL]  ") + what); ok += cond; fail += (not cond)
def sha(b): return hashlib.sha256(b).hexdigest()
def upload(name, data, c=None):
    c = c or Client(PORT)
    r = c.hello(name, data); assert r and r[1] == HELLO_ACK, r
    n = (len(data) + 1023) // 1024
    for i in range(n):
        c.send(DATA, i, data[i*1024:(i+1)*1024]); a = c.recv()
        assert a and a[1] == ACK and a[3] == i and a[2] == c.sid, (i, a)
    c.send(FIN, n); return c, c.recv(), n

print("== happy path: 12 B, 1023, 1024, 1025, 4096 random, 0 B")
for name, data in [("small.txt", open(f"{SRC}/small.txt","rb").read()),
                   ("b1023", os.urandom(1023)), ("b1024", os.urandom(1024)),
                   ("b1025", os.urandom(1025)), ("random.bin", open(f"{SRC}/random.bin","rb").read()),
                   ("empty.txt", b"")]:
    c, r, n = upload(name, data)
    status = struct.unpack(">H", r[4])[0] if r and r[1] == FIN_ACK else None
    check(r and r[1] == FIN_ACK and r[3] == n and status == 0 and r[2] == c.sid,
          f"{name}: FIN_ACK seq={n} status=0 sid matches")
    p = f"{D}/{name}"
    check(os.path.exists(p) and sha(open(p,"rb").read()) == sha(data), f"{name}: sha256 matches ({len(data)} B)")
leftovers = [f for f in os.listdir(D) if f.startswith(".")]
check(leftovers == [], f"no .part/.meta left behind {leftovers}")

print("== lost FIN_ACK: a repeated FIN gets the same FIN_ACK (linger)")
c, r, n = upload("linger.txt", b"x" * 3000)
c.send(FIN, n); r2 = c.recv()
check(r2 and r2[1] == FIN_ACK and r2[4] == r[4], "second FIN answered with an identical FIN_ACK")

print("== .meta while transferring")
c = Client(PORT); data = os.urandom(3 * 1024); c.hello("meta.bin", data)
c.send(DATA, 0, data[:1024]); c.recv()
crc = zlib.crc32(data) & 0xFFFFFFFF
meta = open(f"{D}/.meta.bin.{crc:08x}.meta").read()
kv = dict(l.split("=", 1) for l in meta.splitlines())
check(list(kv) == ["version","name","size","crc32","block_size","blocks_committed","updated_at"]
      and kv["name"] == "meta.bin" and kv["size"] == "3072" and kv["crc32"] == f"{crc:08x}"
      and kv["blocks_committed"] == "0", "keys in the documented order, committed=0 at open")
check(os.path.getsize(f"{D}/.meta.bin.{crc:08x}.part") == 1024, ".part holds exactly block 0")
print("== premature FIN is ignored, transfer continues")
c.send(FIN, 3); check(c.recv() is None, "FIN at block 1/3 gets no reply")
for i in (1, 2): c.send(DATA, i, data[i*1024:(i+1)*1024]); c.recv()
c.send(FIN, 3); r = c.recv()
check(r and r[1] == FIN_ACK, "FIN after the last block is answered")
check(not os.path.exists(f"{D}/.meta.bin.{crc:08x}.meta"), ".meta unlinked after publish")

print("== packets that must not touch the session")
c = Client(PORT); data = os.urandom(2048); c.hello("junk.bin", data)
c.send(DATA, 0, data[:1024], sid=c.sid ^ 1); check(c.recv() is None, "wrong session_id: silent drop")
b = bytearray(pack(DATA, c.sid, 0, data[:1024])); b[30] ^= 1; c.send_raw(bytes(b))
check(c.recv() is None, "flipped bit (CRC fails): silent drop")
other = Client(PORT); other.sid, other.data = c.sid, c.data
other.send(DATA, 0, data[:1024]); check(other.recv() is None and c.recv() is None, "right sid from another port: silent drop")
c.send(DATA, 5, data[:1024]); check(c.recv() is None, "DATA beyond expected: ignored")
crc = zlib.crc32(data) & 0xFFFFFFFF
check(os.path.getsize(f"{D}/.junk.bin.{crc:08x}.part") == 0, "nothing was written by any of them")

print("== failures end in ERR carrying the session id, repeated on demand")
c = Client(PORT); data = os.urandom(1500); c.hello("badcrc.bin", data, crc=0xDEADBEEF)
c.send(DATA, 0, data[:1024]); c.recv(); c.send(DATA, 1, data[1024:]); c.recv()
c.send(FIN, 2); r = c.recv()
check(r and r[1] == ERR and err(r)[0] == 4 and r[2] == c.sid, f"CRC mismatch -> ERR 4 with sid: {r and err(r)}")
check(os.path.exists(f"{D}/.badcrc.bin.deadbeef.part") and not os.path.exists(f"{D}/badcrc.bin"),
      ".part kept, nothing under the final name")
c.send(FIN, 2); r2 = c.recv(); check(r2 and r2[4] == r[4], "retransmitted FIN gets the same ERR")

c = Client(PORT); data = os.urandom(2048); c.hello("short.bin", data)
c.send(DATA, 0, data[:512]); r = c.recv()
check(r and r[1] == ERR and err(r)[0] == 6 and r[2] == c.sid, f"short non-final block -> ERR 6: {r and err(r)}")

print("== repeated HELLO from the same socket: same HELLO_ACK, one child")
c = Client(PORT); data = os.urandom(3000)
r1 = c.hello("dup.bin", data); r2 = c.hello("dup.bin", data)
check(r1 and r2 and r1[1] == r2[1] == HELLO_ACK and r1[4] == r2[4],
      "second HELLO gets an identical HELLO_ACK (same session, same port)")
c, r, n = upload("dup.bin", data, c)
check(r and r[1] == FIN_ACK and sha(open(f"{D}/dup.bin", "rb").read()) == sha(data),
      "the transfer completes on that one session")
o, r, n = upload("dup.bin", data)
check(r and r[1] == FIN_ACK and o.sid != c.sid, "same file from another socket -> its own session")

print("== same file from a new socket on the same host: the old session is stopped")
a = Client(PORT); data = os.urandom(5000)
a.hello("sup.bin", data); a.send(DATA, 0, data[:1024]); ra = a.recv()
check(ra and ra[1] == ACK and ra[3] == 0, "first sender: block 0 acknowledged")
b, r, n = upload("sup.bin", data)
check(r and r[1] == FIN_ACK and b.sid != a.sid and sha(open(f"{D}/sup.bin", "rb").read()) == sha(data),
      "restarted sender completes on its own session")
a.send(DATA, 1, data[1024:2048])
check(a.recv() is None, "the first session no longer answers")

print("== same file from another host while a session holds it: SESSION_BUSY")
a = Client(PORT); data = os.urandom(5000)
a.hello("busy.bin", data); a.send(DATA, 0, data[:1024]); a.recv()
o = Client(PORT); o.s.bind(("127.0.0.2", 0))      # another source address
r = o.hello("busy.bin", data)
check(r and r[1] == HELLO_ACK, "the parent still answers the HELLO")
r = o.recv()                                     # the child's ERR, from the data port
check(r and r[1] == ERR and err(r)[0] == 1 and r[2] == o.sid,
      f"its child cannot lock the .part -> ERR 1 SESSION_BUSY: {r and err(r)}")
for i in range(1, 5):
    a.send(DATA, i, data[i*1024:(i+1)*1024]); a.recv()
a.send(FIN, 5); r = a.recv()
check(r and r[1] == FIN_ACK and sha(open(f"{D}/busy.bin", "rb").read()) == sha(data),
      "the session holding the lock completes undisturbed")

print("== an existing name is never replaced: name (1).ext, name (2).ext")
first, second = os.urandom(2500), os.urandom(1500)
for data in (first, first, second):
    c, r, n = upload("rep.pdf", data)
    assert r and r[1] == FIN_ACK, r
files = {f: open(f"{D}/{f}", "rb").read() for f in os.listdir(D) if f.startswith("rep")}
check(sorted(files) == ["rep (1).pdf", "rep (2).pdf", "rep.pdf"], f"three uploads, three files: {sorted(files)}")
check(files.get("rep.pdf") == first and files.get("rep (1).pdf") == first and
      files.get("rep (2).pdf") == second, "each one intact, in upload order")
for name, expect in [("noext", "noext (1)"), (".rc", ".rc (1)"), ("a.tar.gz", "a.tar (1).gz")]:
    upload(name, b"one"); upload(name, b"two")
    check(os.path.exists(f"{D}/{expect}") and open(f"{D}/{expect}", "rb").read() == b"two",
          f"{name} twice -> {expect}")

print("== name validation in the parent (ERR with session_id 0)")
c = Client(PORT); r = c.hello(None, b"abc", raw_name=b"a\nblocks_committed=999")
check(r and r[1] == ERR and err(r)[0] == 6 and r[2] == 0, "newline in name -> ERR 6, sid 0")
r = c.hello(None, b"abc", raw_name=b"../etc/passwd")
check(r and r[1] == ERR and err(r)[0] == 6, "path traversal still rejected")

print(f"\n passed: {ok}  failed: {fail}")
sys.exit(1 if fail else 0)
