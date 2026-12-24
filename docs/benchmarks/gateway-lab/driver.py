"""Runs inside the lab client. Holds the tunnel open while one load command runs."""
import subprocess, sys
sys.path.insert(0, "/point")
from linux_check import connect
with connect() as control:
    print(subprocess.run(sys.argv[1:], capture_output=True, text=True, timeout=120).stdout.strip(), flush=True)
    control.sendall(b"X")
    control.recv(1)
