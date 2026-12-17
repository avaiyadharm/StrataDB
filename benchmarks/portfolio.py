"""Bounded Release workloads. Run at the repository root with the build directory."""
import json
import os
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.request import Request, urlopen

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tests"))
sys.path.insert(0, str(root))
from studio_integration import studio_gateway
from network_integration import connect, server

build = Path(sys.argv[1]).resolve()
native = build / "stratadb_server"
replica = build / "stratadb_replica"


def measure(name, count, operation):
    times = []
    for i in range(count):
        start = time.perf_counter_ns()
        operation(i)
        times.append((time.perf_counter_ns() - start) / 1000)
    print(name, "n", count, "median_us", statistics.median(times), "p95_us", sorted(times)[94],
          "ops_s", round(count * 1e6 / sum(times), 2))


def run(*args):
    subprocess.run(list(map(str, args)), check=True)


def inspections(directory):
    file = directory / "test.sdb"
    with server(native, file) as port, connect(port=port) as db:
        db.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, amount INTEGER)")
        db.execute("INSERT INTO items VALUES (1, 0)")
        for batch in (False, True):
            start = time.perf_counter_ns()
            if batch:
                db.begin()
            for _ in range(100):
                db.execute("UPDATE items SET amount = amount + 1 WHERE id = 1")
            if batch:
                db.commit()
            print("batch" if batch else "autocommit", "100_updates_ms", (time.perf_counter_ns()-start)/1e6)
        assert db.query("SELECT * FROM items") == [(1, 200)]
        def lookup(_):
            assert db.query("SELECT amount FROM items WHERE id = 1") == [(200,)]
        def frames(_):
            assert db.inspect("frames")[0]["frame"] == 0
        measure("sdk_lookup", 100, lookup)
        measure("sdk_frames", 100, frames)
        with studio_gateway(port) as gateway:
            def http(_):
                req = Request(f"http://127.0.0.1:{gateway}/api/query",
                              b'{"sql":"SELECT amount FROM items WHERE id = 1"}',
                              {"Content-Type": "application/json"})
                with urlopen(req, timeout=5) as response:
                    assert json.load(response)["rows"] == [[200]]
            measure("studio_lookup", 100, http)
    with server(native, file) as port, connect(port=port) as db:
        assert db.query("SELECT * FROM items") == [(1, 200)]


def revision():
    # A source archive can even be extracted inside an unrelated Git checkout.
    if not (root / ".git").exists():
        return "source archive (no Git metadata)"
    try:
        def git(*args):
            return subprocess.check_output(["git", *args], cwd=root, text=True,
                                           stderr=subprocess.DEVNULL).strip()
        return git("rev-parse", "HEAD") + (" + local changes" if git("status", "--porcelain") else "")
    except (OSError, subprocess.CalledProcessError):
        return "unknown (Git unavailable)"


print("revision", revision())
os.environ["STRATADB_TEST_INSTALL_TIMING"] = "1"
run(sys.executable, "benchmarks/network_bench.py", native)
for trial in range(3):
    print("trial", trial+1)
    with tempfile.TemporaryDirectory() as temp:
        directory = Path(temp)
        run(build / "inspection_bench", directory / "native.sdb")
        inspections(directory)
        run(build / "optimizer_bench", directory / "optimizer.sdb")
        for mode in ("seed", "stream", "collect", "hash_join", "nested_join"):
            run(build / "query_bench", directory / "queries.sdb", mode)
        run(build / "tests/stratadb_replication_tests", "snapshot_benchmark")
        run(sys.executable, "benchmarks/replicated_sql_bench.py", replica)
        run(sys.executable, "tests/snapshot_install.py", replica)
