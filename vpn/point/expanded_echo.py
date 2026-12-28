"""An isolated test-only echo sink. The address belongs to this namespace."""
import os
import socket
from pathlib import Path
from linux_check import check

check(os.getenv("FORTIS_DISPOSABLE_LAB") == "yes", "private lab required")
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2**20)
    sock.bind(("1.1.1.1", 53))
    Path("echo.ready").touch()
    while True:
        payload, addr = sock.recvfrom(1500)
        check(len(payload) >= 4 and int.from_bytes(payload[:2], "big") == addr[1] - 50000,
              "incorrect lease")
        sock.sendto(payload, addr)
