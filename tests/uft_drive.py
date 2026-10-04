"""Independent UFT v1 client for exercising the receiver without the sender.

Written from the protocol spec alone, with struct + zlib only, so it doubles as a check
that the C codec matches a second implementation (zlib.crc32 is the same
IEEE 802.3 CRC-32 as src/common/crc32.c).

    from uft_drive import *
    c = Client(9000)                      # control port of a running receiver
    ack = c.hello("a.txt", b"hello")      # -> (addr, type, sid, seq, payload)
    c.send(DATA, 0, b"hello"); print(c.recv())
    c.send(FIN, 1);            print(c.recv())
"""
import socket
import struct
import zlib

HDR = struct.Struct(">BBHIQI")   # type flags payload_len session_id seq crc32
HELLO, HELLO_ACK, DATA, ACK, FIN, FIN_ACK, ERR = range(1, 8)
NAMES = {1: "HELLO", 2: "HELLO_ACK", 3: "DATA", 4: "ACK", 5: "FIN", 6: "FIN_ACK", 7: "ERR"}


def pack(type_, sid, seq, payload=b""):
    raw = HDR.pack(type_, 0, len(payload), sid, seq, 0) + payload
    crc = zlib.crc32(raw) & 0xFFFFFFFF
    return raw[:16] + struct.pack(">I", crc) + raw[20:]


def unpack(dgram):
    type_, _, plen, sid, seq, crc = HDR.unpack(dgram[:20])
    assert plen == len(dgram) - 20, "payload_len disagrees with the datagram"
    assert zlib.crc32(dgram[:16] + b"\0\0\0\0" + dgram[20:]) & 0xFFFFFFFF == crc, "bad crc"
    return type_, sid, seq, dgram[20:]


def err(reply):
    """(code, message) of an ERR reply."""
    code, mlen = struct.unpack(">HH", reply[4][:4])
    return code, reply[4][4:4 + mlen].decode()


class Client:
    def __init__(self, port, host="127.0.0.1", timeout=1.0):
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.settimeout(timeout)
        self.ctl = (host, port)
        self.host = host

    def recv(self):
        """(addr, type, sid, seq, payload), or None on timeout."""
        try:
            dgram, addr = self.s.recvfrom(2048)
        except socket.timeout:
            return None
        return (addr,) + unpack(dgram)

    def hello(self, name, data, crc=None, raw_name=None):
        """Sends HELLO for `data`; on HELLO_ACK remembers sid and data port."""
        crc = zlib.crc32(data) & 0xFFFFFFFF if crc is None else crc
        n = raw_name if raw_name is not None else name.encode()
        payload = struct.pack(">QIHH", len(data), crc, 1024, len(n)) + n
        self.s.sendto(pack(HELLO, 0, 0, payload), self.ctl)
        r = self.recv()
        if r and r[1] == HELLO_ACK:
            self.sid, self.port, self.bs, self.resume = struct.unpack(">IHHQ", r[4])
            self.data = (self.host, self.port)
        return r

    def send(self, type_, seq, payload=b"", sid=None):
        """Sends one packet of this session to the data port."""
        self.s.sendto(pack(type_, self.sid if sid is None else sid, seq, payload), self.data)

    def send_raw(self, dgram):
        self.s.sendto(dgram, self.data)
