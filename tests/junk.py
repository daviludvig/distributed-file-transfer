# File created to test Issue #6
# Currently, before commiting, the sender side runs:
# - bash tests/test_sender.sh quick
# - bash tests/test_sender.sh full
# - make DEBUG=1
# - ./tests/junk.py 
# - ./tests/junk.py 9000 peer

#!/usr/bin/env python3
"""Test harness (not part of the product): junk-datagram flooder.

Sends random 32-byte datagrams at 10 packets/s to a sender's source port
to check that junk traffic cannot extend the retransmission deadline
(the livelock fixed in #6).

usage: junk.py <sender-port> <peer|other> [seconds]

  peer   binds to 127.0.0.1:9000, so datagrams pass net_same_peer and
         fail uft_unpack (covers the "failed validation" path).
         Requires the receiver to be stopped (port 9000 must be free).
  other  uses an ephemeral port, so datagrams are rejected as coming
         from an unexpected peer.

Expected result with no receiver running: the sender still exits with
code 10 after about 31.5 s.
"""
import os
import socket
import sys
import time

if len(sys.argv) < 3 or sys.argv[2] not in ("peer", "other"):
    sys.exit(__doc__)

port = int(sys.argv[1])
mode = sys.argv[2]
seconds = float(sys.argv[3]) if len(sys.argv) > 3 else 40.0

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
if mode == "peer":
    # peer: bind to the same port as the sender, so it can receive HELLO_ACK
    s.bind(("127.0.0.1", 9000))

end = time.time() + 40
while time.time() < end:
    s.sendto(os.urandom(32), ("127.0.0.1", port))
    time.sleep(0.1)   # 10 packets per second

