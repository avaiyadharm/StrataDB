"""Typed requests for the loopback replica client endpoint."""

import math
import socket
import struct
from dataclasses import dataclass
from typing import Iterable, Literal, Sequence

from .standalone import ProtocolError, _Decoder, _string, _value

Endpoint = tuple[str, int]
Consistency = Literal["local", "quorum"]
_HEADER = struct.Struct("!4sIII")
_MAGIC = b"SRDB"
_VERSION = 1
_CODES = ("OK", "COMMITTED", "NO_CHANGE", "NOT_LEADER", "UNKNOWN", "REJECTED",
          "RESOURCE_EXHAUSTED", "UNAVAILABLE", "IDENTITY_CONFLICT", "STALE_REQUEST", "SEQUENCE_GAP")

SqlValue = bool | int | float | str | None
SqlStatement = tuple[str, Sequence[SqlValue]]


def _parameters(parameters: Sequence[SqlValue]) -> bytes:
    if len(parameters) > 64:
        raise ValueError("Too many clustered SQL parameters")
    return struct.pack("!I", len(parameters)) + b"".join(_value(value) for value in parameters)


@dataclass(frozen=True)
class ReplicaInfo:
    node_id: int
    leader_id: int | None
    term: int
    index: int


@dataclass(frozen=True)
class PeerProgress:
    node_id: int
    next_index: int
    match_index: int


@dataclass(frozen=True)
class NodeStatus:
    replica: ReplicaInfo  # index is durable applied index
    role: str
    last_log_index: int
    commit_index: int
    elections: int
    heartbeats: int
    dropped_datagrams: int
    peers: tuple[PeerProgress, ...]


@dataclass(frozen=True)
class ReadResult:
    replica: ReplicaInfo  # index is durable applied index used for this read
    consistency: Consistency
    truncated: bool
    rows: tuple[tuple[int, str], ...]


@dataclass(frozen=True)
class MutationResult:
    replica: ReplicaInfo  # index is the committed mutation's index
    outcome: Literal["COMMITTED", "NO_CHANGE"]


@dataclass(frozen=True)
class SqlReadResult:
    replica: ReplicaInfo
    consistency: Consistency
    truncated: bool
    columns: tuple[str, ...]
    rows: tuple[tuple[SqlValue, ...], ...]


class ClusterError(Exception):
    def __init__(self, code: str, message: str, replica: ReplicaInfo | None = None):
        super().__init__(message)
        self.code = code
        self.replica = replica


class UnknownCommitOutcome(ClusterError):
    """The request may have committed. Automatic replay is unsafe."""


def _receive(sock: socket.socket, size: int) -> bytes:
    result = bytearray(size)
    view = memoryview(result)
    while view:
        count = sock.recv_into(view)
        if count == 0:
            raise ProtocolError("Replica closed before replying")
        view = view[count:]
    return bytes(result)


class ClusterConnection:
    """Use explicitly configured replica endpoints, with no automatic retry."""

    def __init__(self, endpoints: Iterable[Endpoint], timeout: float = 5.0):
        self.endpoints = tuple(endpoints)
        if not 1 <= len(self.endpoints) <= 3 or len(set(self.endpoints)) != len(self.endpoints):
            raise ValueError("Configure one to three distinct replica client endpoints")
        if any(host != "127.0.0.1" or type(port) is not int or not 1 <= port <= 65535
               for host, port in self.endpoints):
            raise ValueError("Replica client endpoints must use IPv4 loopback and a valid port")
        if not math.isfinite(timeout) or timeout <= 0:
            raise ValueError("Timeout must be finite and positive")
        self.timeout = timeout
        self._closed = False

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self) -> None:
        self._closed = True

    def _request(self, endpoint: Endpoint, payload: bytes, *, mutation: bool = False):
        if self._closed:
            raise RuntimeError("Cluster connection is closed")
        if endpoint not in self.endpoints:
            raise ValueError("Endpoint is outside the configured cluster")
        if not 1 <= len(payload) <= 2048:
            raise ValueError("Replica client request exceeds its size limit")
        possibly_sent = False
        try:
            with socket.create_connection(endpoint, self.timeout) as sock:
                possibly_sent = True
                sock.sendall(_HEADER.pack(_MAGIC, _VERSION, len(payload), 1) + payload)
                magic, version, size, request = _HEADER.unpack(_receive(sock, _HEADER.size))
                if (magic, version, request) != (_MAGIC, _VERSION, 1) or not 25 <= size <= 1024 * 1024:
                    raise ProtocolError("Invalid replica response header")
                data = _Decoder(_receive(sock, size))
                code = data.number("B")
                if code >= len(_CODES):
                    raise ProtocolError("Invalid replica outcome")
                node, leader, term, index = (data.number(fmt) for fmt in ("I", "I", "Q", "Q"))
                if node not in (1, 2, 3) or leader > 3:
                    raise ProtocolError("Invalid replica identity")
                info = ReplicaInfo(node, leader or None, term, index)
                if code >= 3:
                    message = data.string()
                    data.finish()
                    error = UnknownCommitOutcome if code == 4 and mutation else ClusterError
                    raise error(_CODES[code], message, info)
                if mutation:
                    if code not in (1, 2):
                        raise ProtocolError("Replica returned no mutation outcome")
                    data.finish()
                elif code != 0:
                    raise ProtocolError("Invalid replica read outcome")
                return _CODES[code], info, data
        except (OSError, ProtocolError, UnicodeError) as error:
            if mutation and possibly_sent:
                raise UnknownCommitOutcome("UNKNOWN", "Mutation response was lost or invalid") from error
            if isinstance(error, OSError):
                raise ClusterError("UNAVAILABLE", str(error)) from error
            raise

    def snapshots(self, endpoint: Endpoint):
        """Read local compaction and in-flight transfer positions."""
        _, _, data = self._request(endpoint, b"\x08")
        result = {name: data.number("Q") for name in (
            "index", "term", "database_bytes", "retained", "installed", "received", "expected")}
        result["sending"] = [{"peer": peer, "acknowledged": data.number("Q"), "total": data.number("Q")}
                             for peer in (1, 2, 3)]
        data.finish()
        return result

    def status(self, endpoint: Endpoint) -> NodeStatus:
        _, info, data = self._request(endpoint, b"\x01")
        role = data.number("B")
        if role > 2:
            raise ProtocolError("Invalid replica role")
        last, committed, elections, heartbeats, dropped = (data.number("Q") for _ in range(5))
        count = data.number("B")
        if count > 3:
            raise ProtocolError("Too many replica peers")
        peers = tuple(PeerProgress(data.number("I"), data.number("Q"), data.number("Q"))
                      for _ in range(count))
        data.finish()
        return NodeStatus(info, ("follower", "candidate", "leader")[role],
                          last, committed, elections, heartbeats, dropped, peers)

    def read(self, endpoint: Endpoint, table: str, *, consistency: Consistency = "quorum") -> ReadResult:
        if consistency not in ("local", "quorum"):
            raise ValueError("Choose local or quorum read consistency")
        _, info, data = self._request(endpoint, bytes((2 if consistency == "local" else 3,)) + _string(table))
        mode, truncated, count = data.number("B"), data.number("B"), data.number("I")
        if mode != (consistency == "quorum") or truncated > 1 or count > 64:
            raise ProtocolError("Invalid replica read metadata")
        rows = []
        for _ in range(count):
            if data.count() != 2:
                raise ProtocolError("Invalid replica row shape")
            key, value = data.value(), data.value()
            if type(key) is not int or not isinstance(value, str):
                raise ProtocolError("Invalid replica row types")
            rows.append((key, value))
        data.finish()
        return ReadResult(info, consistency, bool(truncated), tuple(rows))

    def mutate(self, endpoint: Endpoint, operation: str, table: str, key: int = 0,
               value: str = "") -> MutationResult:
        try:
            kind = {"create": 1, "insert": 2, "update": 3, "delete": 4}[operation]
        except KeyError as error:
            raise ValueError("Unsupported replicated mutation") from error
        if type(key) is not int or not -(2**63) <= key < 2**63:
            raise ValueError("Key must fit signed BIGINT")
        payload = bytes((4, kind)) + _string(table) + struct.pack("!q", key) + _string(value)
        outcome, info, _ = self._request(endpoint, payload, mutation=True)
        return MutationResult(info, outcome)

    def execute_batch(self, endpoint: Endpoint, client_id: str, sequence: int,
                      statements: Sequence[SqlStatement]) -> MutationResult:
        """Submit one atomic write batch. Retry an unknown result only with the same identity and batch."""
        if type(sequence) is not int or not 1 <= sequence < 2**63:
            raise ValueError("Sequence must be a positive signed BIGINT")
        if not 1 <= len(statements) <= 8:
            raise ValueError("Batch must contain 1–8 statements")
        payload = bytearray(b"\x05" + _string(client_id) + struct.pack("!qB", sequence, len(statements)))
        for sql, parameters in statements:
            payload.extend(_string(sql))
            payload.extend(_parameters(parameters))
            if len(payload) > 2048:
                raise ValueError("Replica client request exceeds its size limit")
        outcome, info, _ = self._request(endpoint, payload, mutation=True)
        return MutationResult(info, outcome)

    def read_sql(self, endpoint: Endpoint, sql: str, parameters: Sequence[SqlValue] = (),
                 *, consistency: Consistency = "quorum") -> SqlReadResult:
        if consistency not in ("local", "quorum"):
            raise ValueError("Choose local or quorum read consistency")
        payload = bytes((6 if consistency == "local" else 7,)) + _string(sql) + _parameters(parameters)
        _, info, data = self._request(endpoint, payload)
        mode, truncated = data.number("B"), data.number("B")
        if mode != (consistency == "quorum") or truncated > 1:
            raise ProtocolError("Invalid replica SQL read metadata")
        columns = tuple(data.string() for _ in range(data.count()))
        count = data.number("I")
        if count > 64:
            raise ProtocolError("Too many replica SQL rows")
        rows = []
        for _ in range(count):
            if data.count() != len(columns):
                raise ProtocolError("Invalid replica SQL row shape")
            rows.append(tuple(data.value() for _ in columns))
        data.finish()
        return SqlReadResult(info, consistency, bool(truncated), columns, tuple(rows))


def connect_cluster(endpoints: Iterable[Endpoint], timeout: float = 5.0) -> ClusterConnection:
    return ClusterConnection(endpoints, timeout)
