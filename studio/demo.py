"""Start Studio and a native SQL server with a disposable inventory dataset."""

import argparse
import select
import subprocess
import tempfile
from pathlib import Path

from server import StudioServer
from stratadb import connect


def run(executable, port):
    with tempfile.TemporaryDirectory(prefix="stratadb-studio-demo-") as directory:
        database = Path(directory) / "inventory.sdb"
        native = subprocess.Popen([executable, str(database), "0", "8"], stdout=subprocess.PIPE, text=True)
        try:
            if not select.select([native.stdout], [], [], 10)[0]:
                raise RuntimeError("The native SQL server did not start")
            ready = native.stdout.readline().split()
            if len(ready) != 2 or ready[0] != "READY":
                raise RuntimeError("The native SQL server did not report its port")
            sql_port = int(ready[1])
            with connect(port=sql_port) as db:
                db.execute("CREATE TABLE inventory (id BIGINT PRIMARY KEY, item VARCHAR(80), quantity INTEGER)")
                db.begin()
                for key, label, count in [(1, "Keyboard", 20), (2, "Monitor", 12), (3, "USB-C cable", 42),
                                          (4, "Notebook", 7), (5, "Mouse", 24), (6, "Desk lamp", 6)]:
                    db.execute("INSERT INTO inventory VALUES (?, ?, ?)", (key, label, count))
                db.execute("CREATE TABLE categories (id BIGINT PRIMARY KEY, category VARCHAR(32))")
                for key, category in enumerate(["Input", "Display", "Cable", "Office", "Input", "Office"], 1):
                    db.execute("INSERT INTO categories VALUES (?, ?)", (key, category))
                db.commit()
                db.execute("ANALYZE inventory")
                db.begin()
                db.execute("UPDATE inventory SET quantity = 0 WHERE id = 2")
                db.rollback()
                assert db.query("SELECT quantity FROM inventory WHERE id = 2") == [(12,)]
            with StudioServer(port, sql_port, []) as studio:
                print(studio.origin, flush=True)
                print("Disposable inventory demo · try SELECT * FROM inventory", flush=True)
                try:
                    studio.serve_forever()
                except KeyboardInterrupt:
                    pass
        finally:
            if native.poll() is None:
                native.terminate()
            try:
                native.wait(timeout=5)
            except subprocess.TimeoutExpired:
                native.kill()
                native.wait()
            native.stdout.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", default="./build/stratadb_server")
    parser.add_argument("--port", type=int, default=7410)
    args = parser.parse_args()
    run(args.server, args.port)
