"""Local StrataDB Studio gateway. All database work runs in the native servers."""

import argparse
import base64
import hmac
import ssl
import json
import re
import sys
from dataclasses import asdict
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from socketserver import TCPServer
from urllib.parse import parse_qs, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "sdk/python/src"))
from stratadb import ClusterError, DatabaseError, ProtocolError, connect, connect_cluster

STATIC = Path(__file__).with_name("static")
ASSETS = {"/strata.svg": ("strata.svg", "image/svg+xml"), "/": ("index.html", "text/html"), "/studio.js": ("studio.js", "text/javascript"),
          "/studio.css": ("studio.css", "text/css")}
IDENTIFIER = re.compile(r"[a-z_][a-z_0-9]{0,62}")


def browser_value(value):
    """Preserve signed BIGINTs outside JavaScript's exact integer range."""
    if type(value) is int and abs(value) > 2**53 - 1:
        return str(value)
    if isinstance(value, (list, tuple)):
        return [browser_value(item) for item in value]
    if isinstance(value, dict):
        return {key: browser_value(item) for key, item in value.items()}
    return value


class StudioServer(HTTPServer):
    def __init__(self, port, sql_port, replica_ports, *, credentials=None, context=None, container=False):
        if bool(credentials) != bool(context) or (container and not credentials):
            raise ValueError("HTTPS requires both credentials and a TLS context")
        self.authorization = b"Basic " + base64.b64encode(credentials) if credentials else None
        self.context = context
        super().__init__(("0.0.0.0" if container else "127.0.0.1", port), Handler)
        self.sql_port = sql_port
        self.endpoints = tuple(("127.0.0.1", item) for item in replica_ports)
        scheme = "https" if context else "http"
        self.origin = f"{scheme}://127.0.0.1:{self.server_port}"

    def server_bind(self):
        # HTTPServer resolves the bound address with getfqdn(). Studio already
        # has a numeric loopback address and does not need a hostname.
        TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address

    def get_request(self):
        sock, address = super().get_request()
        sock.settimeout(6)
        if self.context:
            try:
                sock = self.context.wrap_socket(sock, server_side=True)
            except OSError:
                sock.close()
                raise
        return sock, address


class Handler(BaseHTTPRequestHandler):
    def authenticated(self):
        expected = self.server.authorization
        if expected is None or hmac.compare_digest(self.headers.get("Authorization", "").encode(), expected):
            return True
        self.send_response(401)
        self.send_header("WWW-Authenticate", 'Basic realm="StrataDB Studio"')
        self.send_header("Content-Length", "0")
        self.end_headers()
        return False

    def emit(self, status, body, content_type):
        self.send_response(status)
        self.send_header("Content-Type", f"{content_type}; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Security-Policy",
                         "default-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'")
        self.end_headers()
        self.wfile.write(body)

    def json(self, status, payload):
        body = json.dumps(browser_value(payload), allow_nan=False).encode()
        if len(body) > 512 * 1024:
            body = b'{"error":"Result exceeds the Studio response limit"}'
            status = 413
        self.emit(status, body, "application/json")

    def allowed(self):
        return (self.headers.get("Host") == urlsplit(self.server.origin).netloc
                and self.headers.get("Origin", self.server.origin) == self.server.origin
                and self.headers.get("Sec-Fetch-Site") in (None, "none", "same-origin"))

    def do_GET(self):
        if not self.authenticated():
            return
        path = urlsplit(self.path)
        asset = ASSETS.get(path.path)
        if asset and self.headers.get("Host") == urlsplit(self.server.origin).netloc:
            name, content_type = asset
            self.emit(200, (STATIC / name).read_bytes(), content_type)
            return
        if not self.allowed():
            self.json(403, {"error": "Studio accepts local same-origin requests"})
            return
        self.operate(lambda: self.read_api(path.path, parse_qs(path.query, max_num_fields=6)))

    def do_POST(self):
        if not self.authenticated():
            return
        if not self.allowed():
            self.json(403, {"error": "Studio accepts local same-origin requests"})
            return
        if self.path == "/api/replica/sql":
            self.operate(self.replica_query_api)
        elif self.path == "/api/query":
            self.operate(self.query_api)
        else:
            self.json(404, {"error": "Unknown Studio endpoint"})

    def operate(self, action):
        try:
            payload = action()
        except ClusterError as error:
            self.json(409 if error.code == "NOT_LEADER" else 503 if error.code == "UNAVAILABLE" else 400,
                      {"error": str(error), "code": error.code,
                       "replica": asdict(error.replica) if error.replica else None})
        except (ValueError, DatabaseError) as error:
            self.json(400, {"error": str(error)})
        except (OSError, ProtocolError):
            self.json(503, {"error": "The configured native server did not return a valid response"})
        except KeyError:
            self.json(404, {"error": "Unknown Studio endpoint"})
        else:
            self.json(200, payload)

    def read_api(self, path, params):
        if path == "/api/samples":
            return {"queries": getattr(self.server, "samples", {})}
        if path == "/api/inspect":
            if set(params) - {"view", "index", "offset"} or any(len(v) != 1 for v in params.values()):
                raise ValueError("Invalid inspection parameters")
            view = params.get("view", [""])[0]
            index = params.get("index", [""])[0]
            offset = int(params.get("offset", ["0"])[0])
            with connect(port=self.server.sql_port, timeout=4) as db:
                rows = db.inspect(view, index=index, offset=offset, limit=32)
            return {"view": view, "offset": offset, "rows": rows}
        if path in ("/api/catalog", "/api/telemetry"):
            with connect(port=self.server.sql_port, timeout=4) as db:
                if path.endswith("telemetry"):
                    return db.telemetry()
                db.begin(read_only=True)
                table = params.get("table", [""])[0]
                if table:
                    if not IDENTIFIER.fullmatch(table):
                        raise ValueError("Invalid table identifier")
                    return {"schema": asdict(db.execute(f"DESCRIBE {table}")),
                            "indexes": asdict(db.execute(f"SHOW INDEXES FROM {table}"))}
                tables = db.execute("SHOW TABLES").rows
                return {"tables": [row[0] for row in tables[:100]], "truncated": len(tables) > 100}
        if path not in ("/api/cluster", "/api/replica/rows"):
            raise KeyError(path)
        if not self.server.endpoints:
            return {"nodes": []} if path == "/api/cluster" else self.no_cluster()
        with connect_cluster(self.server.endpoints, timeout=4) as cluster:
            if path == "/api/cluster":
                nodes = []
                for endpoint in self.server.endpoints:
                    try:
                        status = asdict(cluster.status(endpoint))
                        try:
                            status["snapshot"] = cluster.snapshots(endpoint)
                        except (ClusterError, OSError, ProtocolError):
                            status["snapshot"] = None
                        nodes.append({"port": endpoint[1], "status": status})
                    except (ClusterError, OSError, ProtocolError) as error:
                        nodes.append({"port": endpoint[1], "error": str(error)})
                return {"nodes": nodes}
            endpoint = "127.0.0.1", int(params.get("port", ["0"])[0])
            table = params.get("table", [""])[0]
            consistency = params.get("consistency", ["local"])[0]
            return asdict(cluster.read(endpoint, table, consistency=consistency))

    @staticmethod
    def no_cluster():
        raise ValueError("No replica client endpoints configured")

    def read_query_json(self):
        if self.headers.get_content_type() != "application/json":
            raise ValueError("Expected a JSON request")
        length = int(self.headers.get("Content-Length", "0"))
        if not 1 <= length <= 16_384:
            raise ValueError("Invalid query request size")
        data = json.loads(self.rfile.read(length))
        if not isinstance(data, dict) or not isinstance(data.get("sql"), str):
            raise ValueError("Expected a SQL string")
        sql = data["sql"].strip()
        if not re.match(r"SELECT\b", sql, re.IGNORECASE):
            raise ValueError("Studio accepts SELECT statements only")
        return data, sql

    def replica_query_api(self):
        data, sql = self.read_query_json()
        port = data.get("port")
        if type(port) is not int:
            raise ValueError("Choose a configured replica endpoint")
        endpoint = "127.0.0.1", port
        consistency = data.get("consistency", "local")
        with connect_cluster(self.server.endpoints, timeout=4) as cluster:
            return asdict(cluster.read_sql(endpoint, sql, consistency=consistency))

    def query_api(self):
        data, sql = self.read_query_json()
        mode = data.get("mode", "query")
        if mode not in ("query", "plan", "analyze"):
            raise ValueError("Unsupported query mode")
        with connect(port=self.server.sql_port, timeout=4) as db:
            db.begin(read_only=True)
            if mode == "query":
                result, truncated = db.preview(sql, limit=64)
                return {**asdict(result), "truncated": truncated}
            prefix = "EXPLAIN ANALYZE " if mode == "analyze" else "EXPLAIN "
            return asdict(db.execute(prefix + sql))

    def log_message(self, *_):
        pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=7410)
    parser.add_argument("--sql-port", type=int, default=7432)
    parser.add_argument("--replica-port", type=int, action="append", default=[])
    parser.add_argument("--tls-cert", type=Path)
    parser.add_argument("--tls-key", type=Path)
    parser.add_argument("--credentials", type=Path)
    parser.add_argument("--container", action="store_true")
    args = parser.parse_args()
    credentials = context = None
    if args.container or args.tls_cert or args.tls_key or args.credentials:
        if not all((args.tls_cert, args.tls_key, args.credentials)):
            parser.error("Supply certificate, key and credentials together")
        credentials = args.credentials.read_bytes().rstrip(b"\r\n")
        user, _, password = credentials.partition(b":")
        if not user or len(password) < 16 or b"\n" in credentials or b"\r" in credentials:
            parser.error("Expected one username:password line with a password of at least 16 bytes")
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(args.tls_cert, args.tls_key)
    if not 0 <= args.port <= 65535 or not 1 <= args.sql_port <= 65535:
        parser.error("Invalid port")
    if args.replica_port:
        with connect_cluster(("127.0.0.1", port) for port in args.replica_port):
            pass
    with StudioServer(args.port, args.sql_port, args.replica_port, credentials=credentials,
                      context=context, container=args.container) as server:
        print(server.origin, flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
