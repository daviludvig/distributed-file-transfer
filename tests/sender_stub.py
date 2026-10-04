#!/usr/bin/env python3
"""Test harness (not product code): fake peers for sender tests.

usage:
  sender_stub.py junk <sender-port> <peer|other> [seconds]
      Floods the sender's source port with random 32-byte datagrams
      (10/s). `peer` binds 127.0.0.1:9000 (needs the receiver stopped);
      `other` uses an ephemeral port. Checks the livelock fix (#6):
      the sender must still exit 10 after ~31.5 s.

  sender_stub.py err <code> [port]
      Fake receiver: answers every HELLO with ERR <code> (default port 9000).
      code 1 (SESSION_BUSY): sender retries, exits 11 after ~27.5 s (#31).
      any other code:        sender exits 11 at once.
"""
import os, socket, struct, sys, time, zlib

def make_err(code, msg=b"stub"):
    payload = struct.pack(">HH", code, len(msg)) + msg
    raw = struct.pack(">BBHIQI", 7, 0, len(payload), 0, 0, 0) + payload
    crc = zlib.crc32(raw) & 0xFFFFFFFF
    return raw[:16] + struct.pack(">I", crc) + raw[20:]


def junk(args):
    if len(args) < 2 or args[1] not in ("peer", "other"):
        sys.exit(__doc__)
    port, mode = int(args[0]), args[1]
    seconds = float(args[2]) if len(args) > 2 else 40.0
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    if mode == "peer":
        s.bind(("127.0.0.1", 9000))
    end = time.time() + seconds
    while time.time() < end:
        s.sendto(os.urandom(32), ("127.0.0.1", port))
        time.sleep(0.1)


def err(args):
    if not args:
        sys.exit(__doc__)
    pkt = make_err(int(args[0]))
    port = int(args[1]) if len(args) > 1 else 9000
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", port))
    while True:
        _, addr = s.recvfrom(2048)
        s.sendto(pkt, addr)


if __name__ == "__main__":
    cmds = {"junk": junk, "err": err}
    if len(sys.argv) < 2 or sys.argv[1] not in cmds:
        sys.exit(__doc__)
    cmds[sys.argv[1]](sys.argv[2:])