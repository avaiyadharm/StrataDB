"""Use the installed wheel with a real native server and a temporary database."""
import select
import subprocess
import sys
import tempfile
from pathlib import Path

from stratadb import connect

with tempfile.TemporaryDirectory() as root:
    with subprocess.Popen([sys.argv[1], str(Path(root) / "install.sdb"), "0"],
                          stdout=subprocess.PIPE) as process:
        try:
            assert select.select([process.stdout], [], [], 10)[0]
            with connect(port=int(process.stdout.readline().split()[1])) as db:
                db.execute("CREATE TABLE items (id BIGINT PRIMARY KEY)")
                db.execute("INSERT INTO items VALUES (?)", (2**63-1,))
                assert db.query("SELECT * FROM items") == [(2**63-1,)]
                assert db.inspect("sessions") and db.inspect("transactions")
                assert db.inspect("pages")[0]["type"] == "metadata"
        finally:
            process.terminate()
            assert process.wait(timeout=8) == 0
