"""Run as root inside a fresh, NIC-free Linux test guest only.

The guest has disposable credentials in /keys, a current monitor-fixture.ts
output in /managed.json, and local builds under /fw/build. Discard after use.
"""
import fcntl
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import struct
import subprocess
import time


def check(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def packet(address):
    source = socket.inet_aton(address)
    target = socket.inet_aton("1.1.1.1")
    udp = struct.pack("!HHHH", 47000, 47001, 12, 0) + b"ping"
    header = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(udp), 1, 0,
                         64, 17, 0, source, target)
    total = sum(struct.unpack("!10H", header))
    while total > 65535:
        total = (total & 65535) + (total >> 16)
    return header[:10] + struct.pack("!H", 65535 - total) + header[12:] + udp


def apply(mode, data, ok=True):
    result = subprocess.run(["/fw/build/fortiswired", mode], input=data.encode(), timeout=5)
    check((result.returncode == 0) == ok, mode)


def test():
    check(os.environ.get("FW_DISPOSABLE_VM") == "yes" and os.geteuid() == 0, "guest only")
    check(Path("/dev/fortiswire-gateway").exists(), "kernel driver required")
    for path in Path("/sys/class/net").iterdir():
        if path.is_dir() and path.name != "lo":
            check(not int((path / "flags").read_text(), 16) & 1, "external interface")
    os.chdir("/keys")
    state = Path("/var/lib/fortis/fortiswire")
    state.mkdir(parents=True, exist_ok=False)
    state.chmod(0o711)
    fixture = json.loads(Path("/managed.json").read_text())
    slot = 1 if fixture.get("dual") else 32
    address = "192.0.2.1" if slot == 1 else f"192.0.2.{slot+1}"
    for name in ("server.key", "server.pem", "ca.pem"):
        shutil.copyfile(name, state / name)
    (state / "server.key").chmod(0o600)
    (state / "gateway.conf").write_text("token-exit 127.0.0.1" + " roam" * 32)
    (state / "lease.pub").write_text(fixture["grantPin"])
    (state / "admission.pub").write_text(fixture["admissionPin"])
    apply("--manage", f"grant {slot} " + fixture["certificate"] + "\n" + Path("client.pem").read_text())
    apply("--leases", fixture["grant"])
    # Simulate a public UDP echo endpoint on an alias confined to this guest.
    echo = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    alias = struct.pack("16sH2x4s16x", b"lo:echo", socket.AF_INET, socket.inet_aton("1.1.1.1"))
    fcntl.ioctl(echo, 0x8916, alias)
    echo.bind(("1.1.1.1", 47001))
    echo.settimeout(3)
    gateway = subprocess.Popen(["/fw/build/fortiswired", "--gateway"], stderr=subprocess.PIPE)
    link = None
    try:
        time.sleep(0.3)
        check(gateway.poll() is None, "gateway startup")
        control, child = socket.socketpair()
        control.settimeout(5)
        host, adapter = socket.socketpair(type=socket.SOCK_DGRAM)
        adapter.setblocking(False)
        host.settimeout(3)
        link = subprocess.Popen([
            "/fw/build/fortis-link", "ticket-client", "127.0.0.2", "41234",
            "127.0.0.1", str(41201+slot), str(adapter.fileno())], stdin=child, stdout=child,
            pass_fds=[adapter.fileno()])
        child.close()
        control.sendall(fixture["ticket"].encode() + b"\n")
        check(control.recv(2, socket.MSG_WAITALL) == bytes([80,slot]), "assigned slot")
        tun = Path(f"/sys/class/net/fwpoint{slot-1}")
        check(not tun.exists(), "premature route")
        control.sendall(b"G")
        check(control.recv(1) == b"R" and tun.exists(), "TUN activation")
        host.send(packet(address))
        data, peer = echo.recvfrom(100)
        check(data == b"ping" and peer == (address, 47000), "uplink")
        echo.sendto(b"pong", peer)
        check(host.recv(1500)[28:] == b"pong", "downlink")
        apply("--leases", fixture["withdrawal"])
        apply("--leases", fixture["grant"], False)
        for _ in range(50):
            if not tun.exists():
                break
            time.sleep(0.05)
        check(not tun.exists() and gateway.poll() is None, "withdrawal")
    finally:
        if link:
            link.terminate()
            link.wait(timeout=3)
        gateway.terminate()
        log = gateway.communicate(timeout=5)[1]
        print(log.decode(), flush=True)
    for direction in (b"sent", b"received"):
        check(b"FortisWire kernel " + direction + b" IP record" in log, "kernel evidence")
    print("Kernel admission, bidirectional UDP and withdrawal passed", flush=True)


if __name__ == "__main__":
    signal.alarm(25)
    test()
