"""One product client per device on the internal bridge. No host network."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from pathlib import Path
import os
import select
import socket
import subprocess
import sys
import time

from agent import datagram
from linux_check import check


def connect(folder):
    for attempt in range(2):
        try:
            with ExitStack() as cleanup:
                link, adapter, slot = open_client(folder, attempt, cleanup)
                return cleanup.pop_all(), link, adapter, slot, int(folder.name)
        except (RuntimeError, OSError) as error:
            if attempt:
                raise
            print("Handshake retry", folder, error, file=sys.stderr, flush=True)
            time.sleep(.35)


def open_client(folder, attempt, cleanup):
    index = int(folder.name)
    # Only listener numbers travel on the wire. The gateway chooses a TUN.
    slot = dedicated + 1 + index % (31 - dedicated)
    adapter, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    ctl, control = socket.socketpair()
    cleanup.enter_context(ctl)
    cleanup.enter_context(adapter)
    ctl.settimeout(7)
    child.setblocking(False)
    with child, control:
        link = subprocess.Popen(
            ["../fortis-link", "ticket-client", local, str(42000+index+attempt*300), server,
             str(41201+slot), str(child.fileno())], cwd=folder,
            stdin=control, stdout=control, pass_fds=(child.fileno(),))
    cleanup.enter_context(link)
    cleanup.callback(link.terminate)
    ctl.sendall((folder / "ticket").read_bytes().strip() + b"\n")
    # A timed socket may return a partial read even with MSG_WAITALL.
    check(ctl.recv(1) == b"P" and ctl.recv(1) == bytes([slot]), f"assignment {index}")
    ctl.sendall(b"G")
    ready = ctl.recv(1)
    if ready in (b"A", b"C", b"K"):
        ready = ctl.recv(1)
    check(ready == b"R", f"admission {index}")
    return link, adapter, slot


def exchange(peers, sequence):
    pending = {}
    for _, link, adapter, slot, index in peers:
        check(link.poll() is None, f"client {index} exited")
        payload = index.to_bytes(2, "big") + sequence.to_bytes(2, "big")
        packet = datagram(False, 50000+index, payload,
                          client=f"192.0.2.{slot+1}", remote="1.1.1.1")
        adapter.send(packet)
        pending[adapter] = packet
    deadline = time.monotonic()+.35
    while pending and (left := deadline-time.monotonic()) > 0:
        for adapter in select.select(list(pending), [], [], left)[0]:
            reply = adapter.recv(1500)
            request = pending[adapter]
            check(reply[12:20] == request[16:20]+request[12:16] and
                  reply[20:24] == request[22:24]+request[20:22] and
                  reply[28:30] == request[28:30], "wrong return route")
            if reply[28:] == request[28:]:
                del pending[adapter]
    return len(pending)


if __name__ == "__main__":
    check(os.getenv("FORTIS_DISPOSABLE_LAB") == "yes", "private gateway required")
    local, server = sys.argv[1:3]
    dedicated = int(sys.argv[3])
    check(dedicated in (3, 8), "unknown pin layout")
    Path("runner.pid").write_text(str(os.getpid()))
    folders = sorted((p for p in Path(".").iterdir() if p.name.isdigit()), key=lambda p: int(p.name))
    check(len(folders) == 255 - dedicated, "expected full product profile")
    peers = []
    failures = 0
    with ExitStack() as stack, ThreadPoolExecutor(14) as pool:
        for sequence in range(2400):
            goal = int(Path("goal").read_text())
            if goal == 0:
                break
            if len(peers) < goal:
                batch = folders[len(peers):min(goal,len(peers)+14)]
                for peer in pool.map(connect,batch):
                    stack.enter_context(peer[0])
                    peers.append(peer)
                time.sleep(.27)
            missing = exchange(peers, sequence)
            failures = failures+1 if missing else 0
            check(failures < 4, f"missing replies on {missing} tunnels")
            if goal == len(peers) and not missing:
                Path(f"ready-{goal}").touch()
                Path("progress").write_text(str(sequence))
            time.sleep(.075)
