"""Compare single-statement and four-statement requests on disposable replicas."""
import socket
import statistics
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "sdk/python/src")]
from replica_processes import Replica, ports, wait_for
from stratadb import connect_cluster

UUID = "19c93cd9-d25c-4198-8183-ad75ea13fa94"
ROWS = 60


def trial(executable, batch_size):
    with tempfile.TemporaryDirectory(prefix="stratadb-batch-bench-") as directory:
        peer_ports = ports()
        client_ports = ports(socket.SOCK_STREAM)
        while set(peer_ports) & set(client_ports):
            client_ports = ports(socket.SOCK_STREAM)
        nodes = []
        endpoints = [("127.0.0.1", port) for port in client_ports]
        try:
            with connect_cluster(endpoints) as client:
                for i, port in enumerate(client_ports, 1):
                    node = Replica(executable, Path(directory), i, peer_ports, port, UUID)
                    nodes.append(node)
                    node.ready()
                primary = wait_for(lambda: next(
                    (endpoint for endpoint in endpoints if client.status(endpoint).role == "leader"), None))
                client.execute_batch(primary, "benchmark", 1, [
                    ("CREATE TABLE items (id BIGINT PRIMARY KEY, value VARCHAR(64))", ())
                ])
                durations = []
                start = time.perf_counter()
                for offset in range(0, ROWS, batch_size):
                    batch = [("INSERT INTO items VALUES (?, ?)", (key, "replicated value"))
                             for key in range(offset, offset + batch_size)]
                    before = time.perf_counter_ns()
                    result = client.execute_batch(primary, "benchmark", 2 + len(durations), batch)
                    durations.append((time.perf_counter_ns() - before) / 1_000_000)
                    assert result.outcome == "COMMITTED"
                seconds = time.perf_counter() - start
                expected = tuple((key, "replicated value") for key in range(ROWS))
                assert client.read_sql(primary, "SELECT * FROM items ORDER BY id").rows == expected
                for endpoint in endpoints:
                    wait_for(lambda: client.read_sql(endpoint, "SELECT * FROM items ORDER BY id",
                                                     consistency="local").rows == expected)
                print(f"{batch_size},{ROWS},{len(durations)},{statistics.median(durations):.3f},{ROWS/seconds:.3f}")
        finally:
            for node in nodes:
                node.stop(crash=True)


if __name__ == "__main__":
    print("rows_per_request,total_rows,requests,request_p50_ms,rows_per_second")
    for count in (1, 4):
        trial(str(Path(sys.argv[1]).resolve()), count)
