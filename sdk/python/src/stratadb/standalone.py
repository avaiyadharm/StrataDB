"""Standard-library client for the local StrataDB protocol."""

import math
import socket
import struct
from dataclasses import dataclass, field

_MAX_FRAME = 1024 * 1024
_HEADER = struct.Struct("!BBHII")


class ProtocolError(Exception):
    """The peer sent an incomplete or incompatible frame."""


class DatabaseError(Exception):
    """The engine rejected a request."""

    def __init__(self, code, offset, message):
        super().__init__(message)
        self.code = code
        self.offset = None if offset == 0xFFFFFFFF else offset


@dataclass
class Result:
    columns: list = field(default_factory=list)
    rows: list = field(default_factory=list)
    affected: int = 0
    plan: dict | None = None


def _string(value):
    content = value.encode("utf-8")
    if len(content) > _MAX_FRAME:
        raise ValueError("String exceeds protocol limit")
    return struct.pack("!I", len(content)) + content


def _value(value):
    if value is None:
        return b"\x00"
    if isinstance(value, bool):
        return bytes((1, value))
    if isinstance(value, int):
        if not -(2**63) <= value < 2**63:
            raise OverflowError("Parameter does not fit BIGINT")
        return b"\x03" + struct.pack("!q", value)
    if isinstance(value, float):
        if not math.isfinite(value):
            raise ValueError("Parameters must be finite")
        return b"\x04" + struct.pack("!d", value)
    if isinstance(value, str):
        return b"\x05" + _string(value)
    raise TypeError(f"Unsupported parameter type {type(value).__name__}")


class _Decoder:
    def __init__(self, payload):
        self.payload = memoryview(payload)
        self.offset = 0

    def take(self, count):
        end = self.offset + count
        if end > len(self.payload):
            raise ProtocolError("Incomplete response payload")
        part = self.payload[self.offset:end]
        self.offset = end
        return part

    def number(self, format_):
        return struct.unpack("!" + format_, self.take(struct.calcsize("!" + format_)))[0]

    def string(self):
        return bytes(self.take(self.number("I"))).decode("utf-8")

    def count(self):
        count = self.number("I")
        if count > 1024:
            raise ProtocolError("Invalid vector size")
        return count

    def optional(self, get):
        flag = self.number("B")
        if flag > 1:
            raise ProtocolError("Invalid plan flag")
        return get() if flag else None

    def plan(self):
        access_names = ("sequential_scan", "index_lookup", "index_range", "nested_loop_join", "hash_join")
        access = self.number("B")
        if access >= len(access_names):
            raise ProtocolError("Invalid plan access path")
        plan = {"access": access_names[access], "table": self.string(), "index": self.string()}
        plan["range"] = self.optional(lambda: {
            "column": self.string(), "low": self.number("q"), "high": self.number("q"),
        })
        for key in ("estimated_table_rows", "estimated_access_rows", "estimated_cost"):
            value = self.optional(lambda: self.number("d"))
            if value is not None and (not math.isfinite(value) or value < 0):
                raise ProtocolError("Invalid plan estimate")
            plan[key] = value
        plan["steps"] = [{
            "operation": self.string(), "relation": self.string(),
            "input_rows": self.optional(lambda: self.number("Q")),
            "output_rows": self.optional(lambda: self.number("Q")),
        } for _ in range(self.count())]
        plan["actual"] = self.optional(lambda: {
            name: self.number("Q") for name in
            ("scanned", "matched", "emitted", "join_candidates", "memory_bytes", "elapsed_microseconds")
        })
        return plan

    def value(self):
        tag = self.number("B")
        if tag == 0:
            return None
        if tag == 1:
            value = self.number("B")
            if value > 1:
                raise ProtocolError("Invalid Boolean")
            return bool(value)
        if tag == 2:
            return self.number("i")
        if tag == 3:
            return self.number("q")
        if tag == 4:
            return self.number("d")
        if tag == 5:
            return self.string()
        raise ProtocolError("Unknown value type")

    def finish(self):
        if self.offset != len(self.payload):
            raise ProtocolError("Trailing response data")


class Connection:
    """One server session. Keep access to a connection serialized."""

    def __init__(self, host, port, timeout):
        if host not in ("127.0.0.1", "localhost"):
            raise ValueError("This client supports loopback servers only")
        self._socket = socket.create_connection(("127.0.0.1", port), timeout)
        self._socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self._request = 0
        self._active = False

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self):
        sock, self._socket = self._socket, None
        if sock is None:
            return
        try:
            sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        finally:
            sock.close()

    def _receive(self, sock, count):
        buffer = bytearray(count)
        view = memoryview(buffer)
        while view:
            size = sock.recv_into(view)
            if not size:
                raise ProtocolError("Server closed before the response ended")
            view = view[size:]
        return buffer

    def _frames(self, kind, sql=None, parameters=()):
        sock = self._socket
        if sock is None or self._active:
            raise RuntimeError("Connection closed or a result is still active")
        payload = bytearray()
        if sql is not None:
            if len(parameters) > 256:
                raise ValueError("Too many parameters")
            payload.extend(_string(sql))
            payload.extend(struct.pack("!I", len(parameters)))
            for item in parameters:
                payload.extend(_value(item))
                if len(payload) > _MAX_FRAME:
                    raise ValueError("Request exceeds frame limit")
        if len(payload) > _MAX_FRAME:
            raise ValueError("Request exceeds frame limit")
        self._request = self._request % 0xFFFFFFFF + 1
        self._active = True
        ended = False
        try:
            sock.sendall(_HEADER.pack(1, kind, 0, self._request, len(payload)) + payload)
            while True:
                version, kind, flags, request, size = _HEADER.unpack(self._receive(sock, _HEADER.size))
                if version != 1 or request != self._request or flags or size > _MAX_FRAME:
                    raise ProtocolError("Invalid response header")
                decoder = _Decoder(self._receive(sock, size))
                if kind == 16:
                    value = [decoder.string() for _ in range(decoder.count())]
                elif kind == 17:
                    value = tuple(decoder.value() for _ in range(decoder.count()))
                elif kind == 18:
                    value = decoder.number("Q")
                    decoder.finish()
                    ended = True
                    yield kind, value
                    return
                elif kind == 19:
                    error = DatabaseError(decoder.number("B"), decoder.number("I"), decoder.string())
                    decoder.finish()
                    ended = error.code != 1
                    raise error
                elif kind == 20:
                    value = decoder.plan()
                else:
                    raise ProtocolError("Unknown response type")
                decoder.finish()
                yield kind, value
        finally:
            self._active = False
            if not ended:
                self.close()

    def _collect(self, kind, sql=None, parameters=()):
        result = Result()
        for response, value in self._frames(kind, sql, parameters):
            if response == 16:
                result.columns = value
            elif response == 17:
                result.rows.append(value)
            elif response == 20:
                result.plan = value
            elif response == 18:
                result.affected = value
        return result

    def execute(self, sql, parameters=()):
        return self._collect(1, sql, parameters)

    def stream(self, sql, parameters=()):
        """Yield rows incrementally. Close the iterator to cancel the connection."""
        frames = self._frames(2, sql, parameters)
        try:
            for kind, value in frames:
                if kind == 17:
                    yield value
        finally:
            frames.close()

    def query(self, sql, parameters=()):
        return list(self.stream(sql, parameters))

    def preview(self, sql: str, parameters=(), *, limit: int = 100) -> tuple[Result, bool]:
        """Return column names and bounded SELECT rows. An incomplete stream closes the connection."""
        if type(limit) is not int or not 1 <= limit <= 100:
            raise ValueError("Preview limit must be 1–100 rows")
        result = Result()
        frames = self._frames(2, sql, parameters)
        try:
            for kind, value in frames:
                if kind == 16:
                    result.columns = value
                elif kind == 17:
                    if len(result.rows) == limit:
                        return result, True
                    result.rows.append(value)
        finally:
            frames.close()
        return result, False

    def begin(self, read_only=False):
        self.execute("BEGIN READ ONLY" if read_only else "BEGIN")

    def commit(self):
        self.execute("COMMIT")

    def rollback(self):
        self.execute("ROLLBACK")

    def inspect(self, view, *, index="", offset=0, limit=32):
        """Return one bounded page of native engine metadata."""
        if view not in ("pages", "frames", "buffer", "tree", "scheduler", "redo", "transactions", "sessions", "slots", "recovery"):
            raise ValueError("Unknown inspection view")
        if type(offset) is not int or not 0 <= offset <= 0xffffffff:
            raise ValueError("Invalid inspection offset")
        if type(limit) is not int or not 1 <= limit <= 64:
            raise ValueError("Inspection limit must be between 1 and 64")
        if not isinstance(index, str) or len(index.encode()) > 128 or (view in ("slots", "tree")) != bool(index):
            raise ValueError("Specify a tree name or heap page identifier for the corresponding view")
        if view == "tree" and offset >= 256:
            raise ValueError("Topology preview is limited to 256 nodes")
        result = self._collect(4, view, (index, offset, limit))
        return [dict(zip(result.columns, row, strict=True)) for row in result.rows]

    def telemetry(self):
        result = self._collect(3)
        return dict(zip(result.columns, result.rows[0], strict=True))


def connect(host="127.0.0.1", port=7432, timeout=10.0):
    return Connection(host, port, timeout)
