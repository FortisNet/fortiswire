"""Run with python3 -B verify.py in the checkout or the extracted source archive."""
import csv
import hashlib
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def require(ok, message):
    if not ok:
        raise ValueError(message)


def run(script, *args):
    return subprocess.check_output([sys.executable, "-B", script, *args], cwd=HERE, text=True)


def verify_managed():
    from statistics import median
    base = HERE / "evidence" if (HERE / "SHA256SUMS").exists() else HERE.parent
    source = (HERE / "managed.tex").read_text()
    columns = []
    for name in ("candidate", "reference"):
        with (base / "docs/benchmarks/native-dtls13" / (name + ".csv")).open() as stream:
            rows = list(csv.reader(stream))
        require(len(rows) == 24 and all(len(r) == 4 and r[:2] == ["DTLSv1.3", "TLS_AES_256_GCM_SHA384"]
                                        for r in rows), "unexpected DTLS series")
        require("{" + ",".join(r[2] for r in rows) + "}" in source, "stale Figure 8")
        times = [float(r[2]) for r in rows]
        require(all(max(times[i:i+12]) == times[i] for i in (0, 12)), "check Figure 8 caption")
        rate = median(float(r[3]) for r in rows)
        columns.append((f"{median(times):.3f} ms", f"{max(times):.3f} ms", f"{rate:,.0f} Mb/s"))
    for left, right in zip(*columns):
        require(f"& {left} & {right}" in source, "stale Table 19")


def verify():
    verify_managed()
    manifest = HERE / "SHA256SUMS"
    if manifest.is_file():
        for line in manifest.read_text().splitlines():
            digest, path = line.split("  ", 1)
            require(hashlib.sha256((HERE/path).read_bytes()).hexdigest() == digest, path)
    run("analyse.py", "--check")
    for name, target in (("report", "tables"), ("factors", "factors"), ("accelerator", "accelerator")):
        expected = (HERE / "matrix" / (target+".tex")).read_text()
        require(run("matrix/"+name+".py") == expected, "stale "+target)
    print(run("matrix/offload.py").strip())
    print(run("matrix/native.py").strip())
    print(run("check_models.py").strip())
    with (HERE/"quotation-audit.csv").open() as stream:
        audit = list(csv.DictReader(stream))
    actual = []
    for file, start in (("wireguard-studies.tex", 19), ("algorithm-sources.tex", 23)):
        for n, line in enumerate((HERE/file).read_text().splitlines(), 1):
            if line.startswith(r"\section{"):
                start += 1
            for phrase in re.findall("“(.*?)”", line):
                digest = hashlib.sha256(" ".join(phrase.split()).encode()).hexdigest()
                actual.append((str(start), file, str(n), digest))
    require(len(actual) == 54 and actual == [(q["section"], q["file"], q["line"], q["excerpt_sha256"])
                                              for q in audit], "quotation ledger mismatch")
    print("Verified all numerical exhibits and 54 quotation fingerprints.")


if __name__ == "__main__":
    verify()
