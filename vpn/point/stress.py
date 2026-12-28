"""Manual multi-gateway load test. Node names identify disposable replicas on test Docker contexts."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import math
import os
from pathlib import Path
import re
import select
import signal
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
PEER = ["python3", "-B", "/point/stress_peer.py"]


def allocation(names, users):
    if not 1 <= len(names) <= 8 or len(set(names)) != len(names):
        raise ValueError("provide 1–8 distinct lab node names")
    if not all(re.fullmatch(r"[a-zA-Z][a-zA-Z0-9_-]{0,39}(@[a-zA-Z][a-zA-Z0-9_.-]{0,62})?", n)
               for n in names):
        raise ValueError("use node labels or label@docker-context, without addresses or URLs")
    if not len(names) <= users <= 300 or users > 64 * len(names):
        raise ValueError("use 1–300 users, 1–64 per node (300 users need at least five nodes)")
    base, extra = divmod(users, len(names))
    return {name: base + (i < extra) for i, name in enumerate(names)}


def docker(*args, timeout=15):
    return subprocess.check_output(["docker", *map(str, args)], timeout=timeout, text=True).strip()


def verify_contexts(plan):
    # Build once on the local engine. Only ship the workers and fixture to peers.
    architecture = docker("info", "--format", "{{.Architecture}}")
    for context in sorted({name.partition("@")[2] for name in plan if "@" in name}):
        endpoint = docker("context", "inspect", context, "--format", "{{.Endpoints.docker.Host}}")
        if not endpoint.startswith(("unix://", "ssh://")):
            raise ValueError("test contexts need a Unix socket or SSH")
        if docker("--context", context, "info", "--format", "{{.Architecture}}") != architecture:
            raise ValueError(f"{context} needs the same CPU architecture as the build engine")


def build(directory):
    subprocess.run(["docker", "run", "--rm", "--pull", "never", "--network", "none",
                    "--cap-drop", "ALL", "--user", f"{os.getuid()}:{os.getgid()}",
                    "-v", f"{ROOT}:/lab:ro", "-v", f"{directory}:/out", "-w", "/lab",
                    "fw-core:local", "make", "-s", "-j2", "OUT=/out",
                    "CPPFLAGS=-Iinclude -Ibench -Itests -DFW_LAB_MAX_DEVICES=64",
                    "LDLIBS=-static -lssl -lcrypto -ldl", "fortis-link", "fortiswired"],
                   check=True, timeout=300)


def line(process, deadline):
    if not select.select([process.stdout], [], [], max(0, deadline - time.monotonic()))[0]:
        raise TimeoutError("lab response timed out")
    data = process.stdout.readline()
    if not data:
        raise RuntimeError(f"lab process ended unexpectedly ({process.poll()})")
    return data.decode().strip()


def health(sample, previous):
    if sample["oom"]:
        return "out of memory"
    if not sample["processes"]:
        return "gateway stopped"
    if previous and sample["processes"] != previous["processes"]:
        return "gateway or worker process changed"
    if len(sample["processes"]) != 5:
        return "expected one supervisor and four workers"
    return "healthy"


def metrics(before, after, size):
    replies = [count - before["replies"][i] for i, count in enumerate(after["replies"])]
    duration = after["seconds"] - before["seconds"]
    total = sum(replies)
    remaining = math.ceil(total * .95)
    p95 = None
    for ms, count in sorted(after["histogram"].items(), key=lambda item: int(item[0])):
        remaining -= count - before["histogram"].get(ms, 0)
        if remaining <= 0 and total:
            p95 = int(ms) + 1
            break
    return dict(seconds=round(duration, 3), replies=total, min_per_user=min(replies),
                p95_ms_upper=p95, payload_mbps=round(8 * size * total / duration / 1e6, 3))


class Node:
    lab = client = gateway = None
    limit = 32
    revision = 0
    previous = None

    def __init__(self, name, users, args, work):
        self.name, self.users, self.args, self.work = name, users, args, work
        self.result = dict(users=users, samples=[], phases=[], errors=[])
        self.log = tempfile.TemporaryFile()
        self.context = name.partition("@")[2]
        self.options = ["--context", self.context] if self.context else []

    def command(self, *args):
        return docker(*self.options, *args)

    def start(self):
        env = {k: v for k, v in os.environ.items() if not k.startswith("FW_")}
        env.update(FW_MANAGED_TEST="1", FW_CAPACITY_TEST="1", FW_SHARED_GATEWAY="yes",
                   FW_TEST_SLOTS="64", FW_STRESS_TEST="1")
        if self.context:
            env["DOCKER_CONTEXT"] = self.context
        self.lab = subprocess.Popen(["sh", "point/linux-test.sh", self.work / "fortis-link"],
                                    env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=self.log, bufsize=0)
        deadline = time.monotonic() + 180
        while True:
            msg = line(self.lab, deadline)
            if msg.startswith("READY "):
                _, client, self.gateway, local, server = msg.split()
                break
        self.command("exec", "-d", self.gateway, *PEER, "echo")
        self.client = subprocess.Popen(["docker", *self.options, "exec", "-i", client, *PEER, local, server,
                                        str(self.args.pps), str(self.args.payload)],
                                       stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log)
        self.sample("initial", 0)

    def capacity(self, *cmd):
        return json.loads(self.command("exec", self.gateway, "./fortiswired", "--capacity", *cmd))

    def traffic(self, count):
        self.client.stdin.write(f"{count}\n".encode())
        self.client.stdin.flush()
        return json.loads(line(self.client, time.monotonic() + 30))

    def sample(self, stage, expected):
        status = self.capacity("status")
        now = json.loads(self.command("exec", self.gateway, *PEER, "sample"))
        item = dict(stage=stage, **status, **now)
        self.result["samples"].append(item)
        if self.previous:
            elapsed = now["seconds"] - self.previous["seconds"]
            item["cpu_pct"] = round((now["cpu_us"] - self.previous["cpu_us"]) / elapsed / 10000, 2)
        self.result["health"] = health(now, self.previous)
        if self.result["health"] != "healthy":
            raise RuntimeError(self.result["health"])
        self.previous = now
        if (status["connected"], status["limit"], status["revision"]) != (expected, self.limit, self.revision):
            raise RuntimeError(f"unexpected capacity at {stage}, expected {expected} live: {status}")
        if status["drain"] != (stage in ("drain", "closed")):
            raise RuntimeError("unexpected drain policy")
        effective = 0 if status["drain"] else self.limit
        if status["draining"] != max(0, expected - effective):
            raise RuntimeError("incorrect number of draining users")
        if status["available"] != max(0, effective - expected):
            raise RuntimeError("incorrect available slots")

    def begin(self, stage, target):
        prior = min(self.users, self.limit) if stage.startswith("grow") else self.users
        started = time.monotonic()
        if stage == "drain":
            self.capacity("drain")
            self.revision += 1
        elif self.limit != target:
            self.capacity("resize", self.revision, self.limit, target)
            self.limit = target
            self.revision += 1
        phase = dict(stage=stage, change_ms=round(1000 * (time.monotonic() - started)))
        self.result["phases"].append(phase)
        if stage != "baseline":
            self.sample(stage, prior)
        self.active = min(self.users, target) if stage == "baseline" or stage.startswith("grow") else self.users
        phase["connected"] = self.active
        self.traffic(self.active)
        self.sample(stage, self.active)
        phase["ready_ms"] = round(1000 * (time.monotonic() - started))

    def renew(self):
        self.traffic(-1)
        self.sample("rotated", self.active)
        self.result["rotations"] = self.result.get("rotations", 0) + 1

    def hold(self, name):
        self.result["phases"].append(dict(stage=name, connected=self.active))
        self.measure()

    def measure(self):
        self.before = self.traffic(self.active)

    def end(self, stage):
        data = metrics(self.before, self.traffic(self.active), self.args.payload)
        self.result["phases"][-1].update(data)
        self.sample(stage, self.active)
        if not data["min_per_user"]:
            raise RuntimeError(f"silent tunnel during {stage}")

    def finish(self):
        counts = self.traffic(0)
        sent = counts["sent"]
        lost = sent - sum(counts["replies"])
        self.result.update(sent=sent, lost=lost, loss_pct=round(lost * 100 / sent, 4))
        deadline = time.monotonic() + 10
        while self.capacity("status")["connected"] and time.monotonic() < deadline:
            time.sleep(.2)
        self.sample("closed", 0)
        if lost / sent > .01:
            raise RuntimeError("more than 1% unanswered packets")

    def close(self):
        errors = self.result["errors"]
        if self.gateway:
            try:
                info = json.loads(self.command("inspect", "--format", "{{json .}}", self.gateway))
                state = info["State"]
                self.result.update(running=state["Running"], oom_killed=state["OOMKilled"],
                                   restarts=info["RestartCount"], exit_code=state["ExitCode"])
                if not state["Running"] or state["OOMKilled"] or info["RestartCount"]:
                    self.result["health"] = "container failure"
                    errors.append("gateway container stopped, restarted or OOM killed")
                elif errors:
                    self.result["health"] = "unknown"
                    diagnostic = json.loads(self.command("exec", self.gateway, *PEER, "sample"))
                    self.result["diagnostic"] = diagnostic
                    self.result["health"] = health(diagnostic, self.previous)
            except Exception as exc:
                self.result["health"] = "unknown"
                errors.append(str(exc))
        for proc in (self.client, self.lab):
            if proc:
                try:
                    proc.communicate(b"finished\n" if proc is self.lab else b"", timeout=35)
                    if proc.returncode:
                        errors.append(f"{proc.args[0]} exited {proc.returncode}")
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
                    errors.append("cleanup timed out")
        if errors:
            self.log.seek(0)
            print(self.name, errors, self.log.read()[-400:].decode(errors="replace"), file=sys.stderr)
        self.log.close()


def run(nodes, seconds, soak_minutes=0):
    with ThreadPoolExecutor(len(nodes)) as pool:
        def all_nodes(method, *args):
            jobs = [(n, pool.submit(method, n, *args)) for n in nodes]
            for node, job in jobs:
                try:
                    job.result()
                except Exception as exc:
                    node.result["errors"].append(f"{method.__name__}: {exc}")
            if method != Node.close and any(n.result["errors"] for n in nodes):
                raise RuntimeError(f"{method.__name__} failed")

        try:
            all_nodes(Node.start)
            for stage, target in [("baseline", 32), ("grow48", 48), ("grow64", 64),
                                  ("lower48", 48), ("lower32", 32), ("drain", 32)]:
                all_nodes(Node.begin, stage, target)
                all_nodes(Node.measure)
                print(stage, sum(n.active for n in nodes), "concurrent users", flush=True)
                time.sleep(seconds)
                all_nodes(Node.end, stage)
                if stage == "grow64" and soak_minutes:
                    for minute in range(soak_minutes):
                        if minute % 2 == 0:
                            all_nodes(Node.renew)
                        name = f"soak-{minute + 1}"
                        all_nodes(Node.hold, name)
                        time.sleep(60)
                        all_nodes(Node.end, name)
                        print(name, "verified", flush=True)
                if stage == "grow64" and (soak_minutes or seconds > 25):
                    all_nodes(Node.renew)
            all_nodes(Node.finish)
        finally:
            all_nodes(Node.close)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nodes", nargs="+", required=True)
    parser.add_argument("--users", type=int, required=True)
    parser.add_argument("--soak-minutes", type=int, default=0, help="additional peak hold (0–60)")
    parser.add_argument("--seconds", type=int, default=10, help="hold time per phase (1–45)")
    parser.add_argument("--pps", type=int, default=25, help="requests per second per user (1–100)")
    parser.add_argument("--payload", type=int, default=900, help="UDP payload bytes (64–1100)")
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()
    try:
        plan = allocation(args.nodes, args.users)
    except ValueError as exc:
        parser.error(str(exc))
    if not (1 <= args.seconds <= 45 and 0 <= args.soak_minutes <= 60 and 1 <= args.pps <= 100 and 64 <= args.payload <= 1100):
        parser.error("out of range, see --help")
    report = args.report.resolve()
    os.chdir(ROOT)
    if os.getenv("DOCKER_HOST") or not docker("context", "inspect", "--format",
                                               "{{.Endpoints.docker.Host}}").startswith("unix://"):
        parser.error("select a local Docker context")
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    with report.open("x") as output, tempfile.TemporaryDirectory() as directory:
        nodes = [Node(k, v, args, Path(directory)) for k, v in plan.items()]
        results = dict(passed=False, parameters=vars(args), nodes={n.name: n.result for n in nodes})
        try:
            verify_contexts(plan)
            build(directory)
            run(nodes, args.seconds, args.soak_minutes)
            results["passed"] = not any(n.result["errors"] for n in nodes)
        except Exception as exc:
            results["error"] = str(exc)
            print(exc, file=sys.stderr)
        finally:
            for node in nodes:
                data = node.result
                print(node.name, data.get("health", "unknown"),
                      "peak users", max((s["connected"] for s in data["samples"]), default=0),
                      "unanswered", data.get("lost", "?"), "/", data.get("sent", "?"))
            json.dump(results, output, default=str, indent=2)
            print("PASS" if results["passed"] else "FAIL", report)
        return int(not results["passed"])


if __name__ == "__main__":
    sys.exit(main())
