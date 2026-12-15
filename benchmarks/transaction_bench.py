"""Time committed SQL updates through comparable StrataDB shell binaries."""

import argparse
import csv
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def shell(executable, file, sql):
    result = subprocess.run([executable, str(file)], input=sql, text=True,
                            capture_output=True, check=True)
    return result.stdout.strip()


def benchmark(previous, current, updates, runs):
    output = csv.writer(sys.stdout, lineterminator="\n")
    output.writerow(["run", "mode", "updates", "wall_seconds", "updates_per_second"])
    body = "UPDATE accounts SET balance = balance + 1 WHERE id = 1;\n" * updates
    workload = [
        ("previous_final_sync", previous, body),
        ("redo_autocommit", current, body),
        ("redo_single_transaction", current, "BEGIN;\n" + body + "COMMIT;\n"),
    ]
    for run in range(1, runs + 1):
        # Rotate the ordering so warm system caches do not always favor the same mode.
        for mode, executable, script in workload[run % 3:] + workload[:run % 3]:
            with tempfile.TemporaryDirectory(prefix="stratadb-commit-bench-") as directory:
                file = Path(directory) / "accounts.sdb"
                shell(executable, file, "CREATE TABLE accounts (id INTEGER PRIMARY KEY, balance BIGINT);"
                      "INSERT INTO accounts VALUES (1,0);")
                start = time.perf_counter()
                shell(executable, file, script)
                seconds = time.perf_counter() - start
                answer = shell(executable, file, "SELECT balance FROM accounts WHERE id = 1;")
                if answer != f"balance\n{updates}":
                    raise RuntimeError(f"{mode} reopen returned {answer}")
                output.writerow([run, mode, updates, f"{seconds:.6f}", f"{updates/seconds:.2f}"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("previous")
    parser.add_argument("current")
    parser.add_argument("--updates", type=int, default=200)
    parser.add_argument("--runs", type=int, default=3)
    args = parser.parse_args()
    if args.updates < 1 or args.runs < 1:
        parser.error("updates and runs must be positive")
    benchmark(args.previous, args.current, args.updates, args.runs)
