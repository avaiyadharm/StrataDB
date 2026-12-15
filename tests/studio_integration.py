"""Verify Studio HTTP responses originate from the native database."""

import json
import sys
import tempfile
import threading
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, urlopen

repo = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo))
from studio.server import StudioServer
from network_integration import server
from stratadb import connect


def main(executable):
    with tempfile.TemporaryDirectory(prefix="stratadb-studio-test-") as directory:
        with server(executable, Path(directory) / "demo.sdb") as port:
            with connect(port=port) as db:
                db.execute("CREATE TABLE items (id BIGINT PRIMARY KEY, value VARCHAR(50))")
                db.execute("INSERT INTO items VALUES (?, ?)", (2**63 - 1, "native storage"))
            with StudioServer(0, port, []) as studio:
                thread = threading.Thread(target=studio.serve_forever)
                thread.start()
                try:
                    check(studio.origin)
                finally:
                    studio.shutdown()
                    thread.join()


def check(origin):
    def request(path, body=None, headers=None):
        headers = dict(headers or {})
        payload = None if body is None else json.dumps(body).encode()
        if payload is not None:
            headers["Content-Type"] = "application/json"
        try:
            response = urlopen(Request(origin + path, payload, headers), timeout=6)
        except HTTPError as error:
            response = error
        with response:
            data = response.read()
            return response.status, (json.loads(data) if response.headers.get_content_type() ==
                                     "application/json" else data)

    assert b"StrataDB Studio" in request("/")[1]
    assert request("/", headers={"Sec-Fetch-Site": "cross-site"})[0] == 200
    assert request("/api/catalog", headers={"Sec-Fetch-Site": "cross-site"})[0] == 403
    assert request("/studio.js")[0] == 200
    assert request("/api/catalog")[1]["tables"] == ["items"]
    schema = request("/api/catalog?table=items")[1]
    assert schema["schema"]["rows"][0][:2] == ["id", "BIGINT"]
    assert schema["indexes"]["rows"][0][1] == "id"
    assert request("/api/telemetry")[0] == 200
    assert request("/api/query", {"sql": "SELECT * FROM items"})[1]["rows"] == [
        [str(2**63 - 1), "native storage"]
    ]
    statement = "SELECT value FROM items WHERE id = 9223372036854775807"
    plan = request("/api/query", {"sql": statement, "mode": "analyze"})[1]["plan"]
    assert plan["access"] == "index_lookup" and plan["actual"] is not None
    assert request("/api/query", {"sql": "DELETE FROM items"})[0] == 400
    assert request("/api/query", {"sql": "SELECT * FROM items; DROP TABLE items"})[0] == 400
    assert request("/api/query", {"sql": statement}, {"Origin": "http://other.invalid"})[0] == 403
    assert request("/api/cluster")[1] == {"nodes": []}
    assert request("/api/catalog")[1]["tables"] == ["items"]
    print("Verified live catalog, typed rows, EXPLAIN ANALYZE, telemetry and Studio request boundaries")


if __name__ == "__main__":
    main(sys.argv[1])
