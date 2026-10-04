"""Shared helpers for the Python tests: start the programs on free ports in a
throwaway directory, and always clean up, even when a test fails.

    from harness import Receiver
    with Receiver() as rx:           # build/receiver on a free port
        Client(rx.port).hello(...)   # rx.dir, rx.log, rx.children()
"""
import os, shutil, signal, socket, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")


def free_port(kind=socket.SOCK_DGRAM):
    """A port nothing is bound to right now, so two runs never collide."""
    with socket.socket(socket.AF_INET, kind) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def binary(name):
    """Path of build/<name>; exits loudly if it is missing, so a test never
    passes vacuously against a program that was not built."""
    path = os.path.join(BUILD, name)
    if not os.access(path, os.X_OK):
        print(f"FAIL  {path} is missing; run make (and make web)")
        sys.exit(2)
    return path


def child_pids(pid):
    out = subprocess.run(["pgrep", "-P", str(pid)], capture_output=True, text=True).stdout
    return [int(p) for p in out.split()]


class Receiver:
    """build/receiver on a free port, storing into a fresh temporary directory."""

    def __init__(self, env=None):
        self.port = free_port()
        self.work = tempfile.mkdtemp(prefix="uft-test.")
        self.dir = os.path.join(self.work, "in")
        self.log = os.path.join(self.work, "receiver.log")
        os.mkdir(self.dir)
        self._log = open(self.log, "w")
        self.proc = subprocess.Popen(
            [binary("receiver"), "-p", str(self.port), "-d", self.dir],
            stdout=self._log, stderr=subprocess.STDOUT,
            env=dict(os.environ, **(env or {})))
        time.sleep(0.4)

    def children(self):
        return child_pids(self.proc.pid)

    def stop(self):
        # Children first: once the parent is gone they are re-parented and
        # pgrep -P can no longer find them.
        for pid in self.children():
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self._log.close()
        shutil.rmtree(self.work, ignore_errors=True)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.stop()


class FileServer:
    """build/fileserver on a free TCP port, reading the given directory."""

    def __init__(self, directory):
        self.port = free_port(socket.SOCK_STREAM)
        self.proc = subprocess.Popen(
            [binary("fileserver"), "-p", str(self.port), "-d", directory],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.4)

    def stop(self):
        self.proc.terminate()
        self.proc.wait()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.stop()


class Checks:
    """Counts [OK]/[FAIL] lines and turns them into an exit code."""

    def __init__(self):
        self.ok = self.fail = 0

    def __call__(self, cond, what):
        cond = bool(cond)
        print(("  [OK]    " if cond else "  [FAIL]  ") + what)
        self.ok += cond
        self.fail += not cond

    def finish(self):
        print(f"\n passed: {self.ok}  failed: {self.fail}")
        sys.exit(1 if self.fail else 0)
