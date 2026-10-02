import sys, os, time; sys.path.insert(0, "tests")
from uft_drive import *
port, mb = int(sys.argv[1]), int(sys.argv[2])
data = os.urandom(mb * 1024 * 1024); n = len(data) // 1024
c = Client(port); c.hello(f"t{mb}.bin", data); t0 = time.monotonic()
for i in range(n): c.send(DATA, i, data[i*1024:(i+1)*1024]); c.recv()
c.send(FIN, n); c.recv(); print(f"{time.monotonic() - t0:.2f}")
