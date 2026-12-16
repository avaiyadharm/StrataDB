"""Run independent durable replicas over loopback peer sockets."""

import os
import select
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path


class Replica:
    def __init__(self, executable, root, node, ports, client_port=None, cluster_uuid=None):
        self.node = node
        self.directory = root / str(node)
        self.directory.mkdir(exist_ok=True)
        self.errors = (self.directory / "stderr.log").open("ab")
        command = [executable, str(node), str(self.directory), *map(str, ports)]
        if client_port is not None:
            command.append(str(client_port))
        if cluster_uuid is not None:
            command.extend(("--cluster-id", cluster_uuid))
        self.process = subprocess.Popen(
            command,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.errors,
        )
        self.buffer = bytearray()

    def get(self, timeout=8):
        end = time.monotonic() + timeout
        while b"\n" not in self.buffer:
            left = end - time.monotonic()
            if left <= 0 or not select.select([self.process.stdout], [], [], left)[0]:
                raise AssertionError(f"Timed out waiting for replica {self.node}")
            data = os.read(self.process.stdout.fileno(), 65536)
            if not data:
                raise AssertionError((self.node, self.process.poll(),
                                      (self.directory / "stderr.log").read_text()))
            self.buffer.extend(data)
        line, _, tail = self.buffer.partition(b"\n")
        self.buffer[:] = tail
        return line.decode()

    def send(self, command):
        self.process.stdin.write(command.encode() + b"\n")
        self.process.stdin.flush()

    def ready(self):
        assert self.get() == f"READY {self.node}"

    def status(self):
        self.send("status")
        status = self.get().split()
        assert status[0] == "STATUS", status
        return status[2], int(status[3]), int(status[6]), int(status[7])

    def mutate(self, sql):
        self.send(sql)
        kind, index = self.get().split()
        assert kind == "PENDING", (kind, index)
        kind, committed, result = self.get().split()
        assert (kind, committed, result) == ("COMMITTED", index, "applied")
        return int(index)

    def rows(self):
        self.send("rows items")
        head, count = self.get().split()
        assert head == "LOCAL_ROWS"
        result = []
        for _ in range(int(count)):
            key, text = self.get().split("\t")
            result.append((int(key), bytes.fromhex(text).decode()))
        return result

    def stop(self, crash=False):
        if self.process.poll() is None:
            self.process.kill() if crash else self.send("quit")
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
                raise
        self.process.stdin.close()
        self.process.stdout.close()
        self.errors.close()
        if not crash:
            assert self.process.returncode == 0, (self.node, (self.directory / "stderr.log").read_text())


def wait_for(check):
    end = time.monotonic() + 8
    while time.monotonic() < end:
        result = check()
        if result:
            return result
        time.sleep(0.03)
    raise AssertionError("Cluster did not converge")


def leader(nodes):
    leaders = [node for node in nodes.values() if node.status()[0] == "leader"]
    return leaders[0] if len(leaders) == 1 else None


def ports(kind=socket.SOCK_DGRAM):
    reservations = [socket.socket(socket.AF_INET, kind) for _ in range(3)]
    try:
        for sock in reservations:
            sock.bind(("127.0.0.1", 0))
        return [sock.getsockname()[1] for sock in reservations]
    finally:
        for sock in reservations:
            sock.close()


def main(executable):
    with tempfile.TemporaryDirectory(prefix="stratadb-processes-") as directory:
        root = Path(directory)
        peer_ports = ports()
        nodes = {}

        def start(node):
            nodes[node] = Replica(executable, root, node, peer_ports)
            nodes[node].ready()

        def stop(node, crash=True):
            nodes.pop(node).stop(crash=crash)

        def all_applied(index):
            return all(replica.status()[3] >= index for replica in nodes.values())

        try:
            for node in (1, 2, 3):
                start(node)
            current = wait_for(lambda: leader(nodes))
            follower = next(replica for replica in nodes.values() if replica is not current)
            follower.send("create items")
            assert follower.get().startswith("NOT_LEADER ")
            current.mutate("create items")
            inserted = current.mutate("insert items 14 original")
            wait_for(lambda: all_applied(inserted))
            assert all(replica.rows() == [(14, "original")] for replica in nodes.values())
            current.send("metrics")
            metrics = current.get().split()
            assert metrics[0] == "METRICS" and int(metrics[1]) >= 1 and len(metrics[5:]) == 3

            failed = current.node
            old_term = current.status()[1]
            stop(failed)
            current = wait_for(lambda: leader(nodes))
            assert current.node != failed and current.status()[1] > old_term
            current.mutate("update items 14 changed")
            current.mutate("insert items 29 transient")
            deleted = current.mutate("delete items 29")

            start(failed)
            wait_for(lambda: all_applied(deleted))
            assert all(replica.rows() == [(14, "changed")] for replica in nodes.values())

            stopped = [node for node in nodes if node != current.node]
            for node in stopped:
                stop(node)
            current.send("insert items 99 without quorum")
            kind, index = current.get().split()
            assert kind == "PENDING"
            time.sleep(0.3)
            _, _, committed, applied = current.status()
            assert committed < int(index) and applied < int(index)
            assert current.rows() == [(14, "changed")]
            for node in tuple(nodes):
                stop(node, crash=False)
        finally:
            for replica in nodes.values():
                replica.stop(crash=True)
    print("Three durable processes verified election, writes, failover, catch-up, and quorum loss")


if __name__ == "__main__":
    main(sys.argv[1])
