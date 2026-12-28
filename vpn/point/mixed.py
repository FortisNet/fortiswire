"""One disposable ticket client. The supervisor keeps sending test datagrams
while the daemon drains and the other client's authorization is removed."""
import os
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

if os.environ.get("FORTIS_DISPOSABLE_LAB") != "yes":
    raise RuntimeError("private lab only")
local, server = sys.argv[1:3]
if len(sys.argv)==3:
    # Serialize the handshakes on the shared listener, then keep all clients
    # active while the shell checks each TUN counter.
    children=[]
    for folder in sorted(Path(".").glob("[0-9]*"),key=lambda f:int(f.name)):
        child=subprocess.Popen([sys.executable,"-B",__file__,local,server,folder.name],cwd=folder)
        children.append(child)
        for _ in range(150):
            if (folder/"live").exists():
                break
            if child.poll() is not None:
                raise RuntimeError("client exited during admission")
            time.sleep(.05)
        else:
            raise RuntimeError("client did not connect")
        time.sleep(.3)
    if not children:
        raise RuntimeError("missing lab credentials")
    Path("live").touch()
    for child in children:
        child.wait()
    sys.exit()
index=int(sys.argv[3])
adapter, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
ctl, control = socket.socketpair()
ctl.settimeout(6)
child.setblocking(False)
with subprocess.Popen(["../fortis-link", "ticket-client", local, str(41301+index), server, "41230",
                       str(child.fileno())], stdin=control, stdout=control,
                      pass_fds=(child.fileno(),)) as link:
    Path("link.pid").write_text(str(link.pid))
    try:
        child.close()
        control.close()
        ctl.sendall(Path("ticket").read_bytes().strip() + b"\n")
        if ctl.recv(2, socket.MSG_WAITALL) != b"P\x1d":
            raise RuntimeError("expected logical slot 29")
        ctl.sendall(b"G")
        # Adaptive mobile controls announce the negotiated suite before R.
        ready = ctl.recv(1)
        if ready in (b"A", b"C", b"K"):
            ready = ctl.recv(1)
        if ready != b"R":
            raise RuntimeError("ticket rejected")
        # The Docker bridge is internal. The packet is counted on the
        # gateway TUN and cannot leave the test network.
        packet = bytearray(struct.pack("!BBHHHBBH4s4sHHHH",69,0,28,1,0,64,17,0,
            socket.inet_aton("192.0.2.30"), socket.inet_aton("1.1.1.1"),1234,53,8,0))
        total = sum(struct.unpack("!10H",packet[:20]))
        while total >> 16:
            total = (total >> 16) + (total & 65535)
        struct.pack_into("!H",packet,10,65535-total)
        Path("live").touch()
        # Keep the lab client alive beyond the ten-minute publisher cutoff.
        for _ in range(14400):
            if link.poll() is not None:
                break
            adapter.send(packet)
            time.sleep(.05)
    finally:
        link.terminate()
