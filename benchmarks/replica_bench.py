"""Measure durable operator acknowledgments across three real replica processes."""

import csv
import math
import statistics
import sys
import tempfile
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from replica_processes import Replica, leader, ports, wait_for


def trial(executable, writer, number):
    with tempfile.TemporaryDirectory(prefix="stratadb-replica-bench-") as directory:
        root = Path(directory)
        nodes = {}
        peer_ports = ports()

        def start(node):
            nodes[node] = Replica(executable, root, node, peer_ports)
            nodes[node].ready()

        try:
            began = time.perf_counter_ns()
            for node in (1, 2, 3):
                start(node)
            primary = wait_for(lambda: leader(nodes))
            startup = (time.perf_counter_ns() - began) / 1000
            primary.mutate("create items")
            samples = []
            began = time.perf_counter_ns()
            for key in range(100):
                operation = time.perf_counter_ns()
                primary.mutate(f"insert items {key} payload")
                samples.append((time.perf_counter_ns() - operation) / 1000)
            elapsed = (time.perf_counter_ns() - began) / 1e9
            old = primary.node
            began = time.perf_counter_ns()
            nodes.pop(old).stop(crash=True)
            primary = wait_for(lambda: leader(nodes))
            failover = (time.perf_counter_ns() - began) / 1000
            recovered_index = primary.mutate("update items 42 recovered")
            began = time.perf_counter_ns()
            start(old)
            wait_for(lambda: all(node.status()[3] >= recovered_index for node in nodes.values()))
            catch_up = (time.perf_counter_ns() - began) / 1000
            expected = [(i, "recovered" if i == 42 else "payload") for i in range(100)]
            assert all(node.rows() == expected for node in nodes.values())
            primary.send("metrics")
            size = int(primary.get().split()[4])
            samples.sort()
            writer.writerow([number, len(samples), round(statistics.median(samples), 2),
                             round(samples[math.ceil(len(samples) * .95) - 1], 2),
                             round(samples[math.ceil(len(samples) * .99) - 1], 2),
                             round(len(samples) / elapsed, 2), round(startup, 2),
                             round(failover, 2), round(catch_up, 2), size])
        finally:
            for node in nodes.values():
                node.stop(crash=True)


def main(executable):
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["trial", "writes", "p50_us", "p95_us", "p99_us", "writes_per_second",
                     "startup_and_election_us", "leader_crash_and_failover_us", "restart_and_catch_up_us",
                     "leader_state_file_bytes"])
    for number in range(1, 4):
        trial(executable, writer, number)


if __name__ == "__main__":
    main(sys.argv[1])
