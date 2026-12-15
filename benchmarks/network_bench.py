"""Measure typed requests and streamed rows over a real loopback connection."""
import csv
import statistics
import sys
import tempfile
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from network_integration import connect, server


def measure(executable):
    output = csv.writer(sys.stdout, lineterminator="\n")
    output.writerow(("mode", "trial", "repetitions", "rows_per_request", "median_us", "p95_us"))
    with tempfile.TemporaryDirectory(prefix="stratadb-net-bench-") as directory:
        with server(executable, Path(directory) / "bench.sdb") as port, connect(port=port) as client:
            client.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, payload VARCHAR(32))")
            client.begin()
            for key in range(1000):
                client.execute("INSERT INTO items VALUES (?, ?)", (key, f"row-{key}"))
            client.commit()
            client.execute("ANALYZE items")
            for trial in range(1, 4):
                for mode, repetitions, rows in (("typed_lookup", 200, 1), ("stream_scan", 30, 1000)):
                    durations = []
                    for repeat in range(repetitions):
                        start = time.perf_counter_ns()
                        if rows == 1:
                            key = (repeat * 137) % 1000
                            correct = client.query("SELECT payload FROM items WHERE id = ?", (key,)) == [(f"row-{key}",)]
                        else:
                            count = 0
                            checksum = 0
                            for (key,) in client.stream("SELECT id FROM items"):
                                count += 1
                                checksum += key
                            correct = count == rows and checksum == 499500
                        durations.append((time.perf_counter_ns() - start) / 1000)
                        if not correct:
                            raise RuntimeError("Unexpected benchmark query result")
                    p95 = sorted(durations)[(len(durations) * 95 + 99) // 100 - 1]
                    output.writerow((mode, trial, repetitions, rows,
                                     f"{statistics.median(durations):.2f}", f"{p95:.2f}"))


if __name__ == "__main__":
    measure(sys.argv[1])
