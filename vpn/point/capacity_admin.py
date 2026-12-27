"""Exercise the running private gateway after the 32 clients have left."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import subprocess

from linux_check import check

check(os.environ.get("FORTIS_DISPOSABLE_LAB") == "yes" and
      Path.cwd() == Path("/run/fw") and Path("daemon.pid").exists(), "lab only")
command = (["/usr/bin/fortis", "vpn"] if Path("/usr/bin/fortis").exists()
           else ["./fortiswired", "--capacity"])


def invoke(*args, reject=False):
    result = subprocess.run([*command, *args], capture_output=True, timeout=8)
    if reject:
        check(result.returncode == 1 and not result.stdout, "expected refusal")
        return
    check(result.returncode == 0, result.stderr.decode())
    return json.loads(result.stdout)


initial = invoke()
check(initial == invoke("slots") == invoke("stats") == invoke("status"), "inconsistent status")
check(initial["provisioned"] == 32 and initial["connected"] == 0, "wrong test profile")
for args in [("slots", "set"), ("slots", "set", "64"), ("slots", "set", "1", "2"),
             ("resume", "extra"), ("--manage",), ("stop",)]:
    invoke(*args, reject=True)
check(invoke() == initial, "invalid command changed state")

# Unique values make every successful write advance exactly one revision.
with ThreadPoolExecutor(max_workers=8) as pool:
    results = list(pool.map(lambda n: invoke("slots", "set", str(n)), range(1, 32)))
check([r["limit"] for r in results] == list(range(1, 32)), "lost update")
versions = sorted(r["revision"] - initial["revision"] for r in results)
check(versions == list(range(1, 32)), "non-serial revisions")
check(invoke() == max(results, key=lambda r: r["revision"]), "inconsistent persisted state")

policy = Path("/var/lib/fortis/fortiswire/capacity.v1")
saved = policy.read_bytes()
try:
    for bad in [b"", b"32 0 1", b"33 0 1\n", b"32 0 1\nextra"]:
        policy.write_bytes(bad)
        invoke("available", reject=True)
        invoke("resume", reject=True)
        check(policy.read_bytes() == bad, "invalid state overwritten")
    policy.write_bytes(saved)
    policy.chmod(0o666)
    invoke("status", reject=True)
finally:
    policy.chmod(0o644)
    policy.write_bytes(saved)
check(invoke("slots", "set", "32")["available"] == 32, "recovery")
print("Concurrent CLI updates, invalid commands and unsafe policy checks passed")
