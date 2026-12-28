"""Inside the disposable network only. One real fortis-link per simulated user."""
from collections import Counter
from contextlib import contextmanager
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import threading
import time

from agent import SERVER, datagram, wait_state
from capacity import host
from linux_check import check


def echo():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.setsockopt(socket.IPPROTO_IP, getattr(socket, "IP_FREEBIND", 15), 1)
        sock.bind((SERVER, 53))
        while True:
            data, source = sock.recvfrom(1500)
            slot = source[1] - 50000
            check(1 <= slot <= 64 and source[0] == host(slot) and data[0] == slot,
                  "source crossed lease")
            sock.sendto(data, source)


def sample():
    # A supervisor can survive a worker crash. Compare process start times too.
    processes = {}
    for stat in Path("/proc").glob("[0-9]*/stat"):
        try:
            fields = stat.read_text().split()
            if fields[1] == "(fortiswired)" and fields[2] != "Z":
                processes[fields[0]] = fields[21]
        except (FileNotFoundError, ProcessLookupError):
            pass
    group = Path("/sys/fs/cgroup")
    cpu = dict(line.split() for line in (group / "cpu.stat").read_text().splitlines())
    events = dict(line.split() for line in (group / "memory.events").read_text().splitlines())
    print(json.dumps(dict(processes=processes, seconds=time.monotonic(),
                          cpu_us=int(cpu["usage_usec"]), throttled=int(cpu["nr_throttled"]),
                          oom=int(events["oom_kill"]), peak_bytes=int((group / "memory.peak").read_text()))))


@contextmanager
def open_peer(slot):
    packet, worker = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    with packet, worker:
        worker.setblocking(False)
        with subprocess.Popen(
                [str(Path("fortis-link").resolve()), "pool-client", local, str(42000 + slot),
                 server, str(41201 + slot), str(worker.fileno())],
                cwd=str(slot), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                pass_fds=(worker.fileno(),), bufsize=0) as process:
            worker.close()
            try:
                wait_state(process, b"P", 10, None)
                wait_state(process, bytes([slot]), 2, None)
                process.stdin.write(b"G")
                wait_state(process, b"R", 6, None)
                yield packet
                process.stdin.write(b"X")
                check(process.wait(timeout=5) == 0, "client shutdown")
            finally:
                process.terminate()


class Peer(threading.Thread):
    def __init__(self, slot):
        super().__init__(daemon=True)
        self.slot = slot
        self.ready = threading.Event()
        self.rotate = threading.Event()
        self.reconnected = threading.Event()
        self.error = None
        self.sent = self.received = 0
        self.latency = Counter()

    def run(self):
        try:
            while not stop.is_set():
                with open_peer(self.slot) as packet:
                    self.exchange(packet)
                if self.rotate.is_set():
                    # Close the old TUN before reusing its pinned slot.
                    stop.wait(.2)
                    self.reconnected.clear()
                    self.rotate.clear()
        except Exception as exc:
            self.reconnected.set()
            self.error = str(exc) or type(exc).__name__
            self.ready.set()

    def exchange(self, packet):
        address = host(self.slot)
        expected = socket.inet_aton(SERVER) + socket.inet_aton(address)
        while not stop.is_set() and not self.rotate.is_set():
            self.sent += 1
            payload = bytes([self.slot]) + self.sent.to_bytes(4, "big") + bytes(size - 5)
            start = time.monotonic()
            packet.send(datagram(False, 50000 + self.slot, payload, client=address))
            while True:
                left = start + .5 - time.monotonic()
                if left <= 0:
                    break
                packet.settimeout(left)
                try:
                    reply = packet.recv(1500)
                except socket.timeout:
                    break
                check(reply[12:20] == expected and reply[28] == self.slot, "crossed lease")
                if int.from_bytes(reply[29:33], "big") < self.sent:
                    continue  # Late replies are already counted as lost.
                check(reply[28:] == payload, "incorrect payload")
                self.received += 1
                self.latency[int((time.monotonic() - start) * 1000)] += 1
                self.ready.set()
                if not self.rotate.is_set():
                    self.reconnected.set()
                break
            stop.wait(max(0, start + 1 / rate - time.monotonic()))


def clients():
    peers = []
    for command in sys.stdin:
        target = int(command)
        # The private protocol retires a session after four minutes.
        # Rotate small groups between holds, never during a drain.
        if target == -1:
            target = len(peers)
            deadline = time.monotonic() + 25
            for start in range(0, target, 8):
                batch = peers[start:start+8]
                for peer in batch:
                    peer.reconnected.clear()
                    peer.rotate.set()
                for peer in batch:
                    check(peer.reconnected.wait(max(0, deadline-time.monotonic())),
                          f"slot {peer.slot} reconnect timeout")
        if target == 0:
            stop.set()
        while len(peers) < target:
            peers.append(Peer(len(peers) + 1))
            peers[-1].start()
        deadline = time.monotonic() + 20
        for peer in peers:
            left = max(0, deadline - time.monotonic())
            if target:
                check(peer.ready.wait(left), f"slot {peer.slot} no response")
            else:
                peer.join(left)
            check(peer.error is None, f"slot {peer.slot} failed: {peer.error}")
            check(peer.is_alive() == bool(target), "unexpected peer state")
        histogram = Counter()
        for peer in peers:
            histogram.update(peer.latency.copy())
        print(json.dumps(dict(replies=[p.received for p in peers], sent=sum(p.sent for p in peers),
                              histogram=histogram, seconds=time.monotonic())), flush=True)
        if not target:
            return


if __name__ == "__main__":
    check(os.getenv("FORTIS_DISPOSABLE_LAB") == "yes" and os.getenv("FW_SHARED_GATEWAY") == "yes",
          "isolated shared gateway required")
    if sys.argv[1] == "echo":
        echo()
    elif sys.argv[1] == "sample":
        sample()
    else:
        local, server = sys.argv[1:3]
        rate, size = map(int, sys.argv[3:])
        stop = threading.Event()
        clients()
