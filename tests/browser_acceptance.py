"""Run on a Chrome-capable machine against disposable native services."""
from pathlib import Path
import os
import socket
import subprocess
import sys
import tempfile
import threading
from contextlib import ExitStack

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root))
from studio.server import StudioServer
from stratadb import connect, connect_cluster, ProtocolError
from replica_processes import Replica, leader, ports, wait_for
from network_integration import server


def check(page, index):
    from playwright.sync_api import expect

    def view(name):
        page.locator(f'button[data-view="{name}"]').click()

    def inspect(kind, expected):
        workspace, label = {
            "frames": ("engine", "Buffer frames"),
            "sessions": ("transactions", "Live sessions"),
            "transactions": ("transactions", "Transaction history"),
            "recovery": ("recovery", "Startup recovery"),
            "tree": ("engine", "B+ Tree"),
        }[kind]
        view(workspace)
        page.locator("#tabs").get_by_role("button", name=label, exact=True).click()
        if kind == "tree":
            page.fill("#engine-index", "")
            page.locator("#engine-index").press("Enter")
        expect(page.locator("#engine-data")).to_contain_text(expected)

    expect(page.locator("#connection")).to_have_text("SQL server connected")
    expect(page.locator("#overview-view")).to_be_visible()
    page.click("#theme")
    expect(page.locator("body.light")).to_be_visible()
    page.reload()
    expect(page.locator("body.light")).to_be_visible()
    page.click("#theme")
    page.keyboard.press("Control+k")
    expect(page.locator("#dialog input")).to_be_focused()
    page.keyboard.press("Escape")
    expect(page.locator("#dialog")).to_be_hidden()
    view("query")
    slider = page.locator("#resize")
    height = int(slider.input_value())
    slider.press("ArrowRight")
    expect(slider).to_have_value(str(height + 10))
    editor = page.locator("#sql")
    editor.fill("SELECT id FROM items WHERE id = 9223372036854775807")
    editor.press("Control+Enter")
    cell = page.locator("#results tbody td:last-child")
    expect(cell).to_have_text("9223372036854775807")
    cell.press("Enter")
    expect(page.locator("#properties")).to_contain_text("9223372036854775807")
    page.keyboard.press("Escape")
    expect(page.locator("#inspector")).to_be_hidden()
    with page.expect_download() as csv:
        page.get_by_role("button", name="CSV", exact=True).click()
    assert "9223372036854775807" in csv.value.path().read_text()
    page.click('button[value="plan"]')
    expect(page.locator(".operator-flow")).to_be_visible()
    page.get_by_role("button", name="Plan JSON").click()
    expect(page.locator("#results .raw")).to_contain_text("steps")
    page.get_by_role("button", name="Diagram").click()
    page.click('button[value="analyze"]')
    page.locator(".operator-flow button").last.click()
    expect(page.locator(".operator-details")).to_contain_text("project")
    page.keyboard.press("Escape")
    editor.fill("SELECT * FROM items WHERE id = -1")
    expect(page.locator("#query-status")).to_contain_text("earlier execution")
    page.get_by_role("button", name="+ New").click()
    expect(editor).to_have_value("")
    page.get_by_role("button", name="Rename", exact=True).click()
    page.get_by_label("Query name").fill("Scratch")
    page.get_by_label("Query name").press("Enter")
    expect(page.locator("#sheets")).to_contain_text("Scratch")
    page.get_by_role("button", name="Close tab").click()
    expect(editor).to_have_value("SELECT * FROM items WHERE id = -1")
    page.locator("#outputs").get_by_text("Results", exact=True).click()
    expect(cell).to_have_text("9223372036854775807")
    page.get_by_role("button", name="History", exact=True).click()
    expect(page.locator(".history-list")).to_contain_text("9223372036854775807")
    page.get_by_role("button", name="Clear history").click()
    page.click('button[value="query"]')
    expect(page.locator("#results")).to_contain_text("No matching rows")
    editor.fill("SELECT id\nFROM items")
    editor.press("Control+Enter")
    expect(page.locator("#query-status")).to_contain_text("First 64 rows")
    editor.fill("SELECT * FROM missing")
    page.click('button[value="query"]')
    expect(page.locator("#results .error")).to_be_visible()
    view("catalog")
    search = page.locator("#tables input")
    search.fill("absent")
    expect(page.locator("#tables")).to_contain_text("No matching tables")
    search.fill("items")
    page.locator("#tables button").first.click()
    expect(page.locator("#schema")).to_contain_text(index)
    view("engine")
    expect(page.locator(".engine-detail")).to_contain_text("metadata")
    page.get_by_role("button", name="Page 1 heap", exact=True).click()
    expect(page.locator(".byte-key")).to_contain_text("Directory")
    page.get_by_role("button", name="Inspect slots").click()
    expect(page.locator("#engine-data")).to_contain_text("directory_offset")
    inspect("frames", "evictable")
    search_frame = page.get_by_placeholder("Frame or page ID")
    search_frame.fill("9999999")
    expect(page.locator(".engine-detail")).to_contain_text("No matching frames")
    search_frame.fill("")
    expect(page.locator(".frames button").first).to_be_visible()
    inspect("sessions", "queue_position")
    inspect("transactions", "opened")
    inspect("recovery", "complete")
    inspect("tree", "Enter an index")
    page.fill("#engine-index", index)
    page.locator("#engine-index").press("Enter")
    expect(page.locator("#engine-data")).to_contain_text("Truncated to 256")
    page.get_by_role("button", name="Expand", exact=True).click()
    expect(page.locator(".canvas.expanded")).to_be_visible()
    page.keyboard.press("Escape")
    expect(page.locator(".canvas.expanded")).to_have_count(0)
    page.get_by_role("button", name="Open child").click()
    expect(page.locator("#engine-data")).to_contain_text("Return to root")
    view("cluster")
    expect(page.locator("#nodes .node")).to_have_count(3)
    expect(page.locator("#nodes")).to_contain_text("leader")
    expect(page.locator("#nodes")).to_contain_text("Snapshot index")
    for width in (1920, 1440, 1280, 1024, 768, 430, 390):
        page.set_viewport_size({"width": width, "height": 844})
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    page.click("#collapse")
    view("query")
    expect(editor).to_be_visible()
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    page.set_viewport_size({"width": 1440, "height": 960})


def run(build, serve=False):
    with tempfile.TemporaryDirectory() as temp, ExitStack() as stack:
        dbfile = Path(temp) / "live.sdb"
        executable = str(build / "stratadb_server")
        with server(executable, dbfile) as port, connect(port=port) as db:
            db.execute("CREATE TABLE items (id BIGINT PRIMARY KEY)")
            db.begin()
            for i in range(8500):
                db.execute("INSERT INTO items VALUES (?)", (i,))
            db.commit()
            index = db.execute("SHOW INDEXES FROM items").rows[0][0]
        with subprocess.Popen([executable, str(dbfile), "0"], stdout=subprocess.PIPE,
                              env=dict(os.environ, STRATADB_TEST_REDO_CRASH="after_wal_publish")) as proc:
            try:
                with connect(port=int(proc.stdout.readline().split()[1])) as db:
                    try:
                        db.execute("INSERT INTO items VALUES (?)", (2**63-1,))
                    except (OSError, EOFError, ProtocolError):
                        pass
                assert proc.wait(timeout=5) == 87
            finally:
                if proc.poll() is None:
                    proc.kill()
        native = ExitStack()
        stack.callback(native.close)
        port = native.enter_context(server(executable, dbfile))
        udp, tcp = ports(), ports(socket.SOCK_STREAM)
        nodes = {}
        for i in range(1, 4):
            node = Replica(str(build / "stratadb_replica"), Path(temp), i, udp, tcp[i-1],
                           "bd545505-b52a-4136-a152-8816e743ca36")
            stack.callback(node.stop, crash=True)
            node.ready()
            nodes[i] = node
        primary = wait_for(lambda: leader(nodes))
        endpoints = [("127.0.0.1", n) for n in tcp]
        with connect_cluster(endpoints) as client:
            result = client.execute_batch(endpoints[primary.node - 1], "studio", 1, [
                ("CREATE TABLE stock (id BIGINT PRIMARY KEY, quantity INTEGER)", ()),
                ("INSERT INTO stock VALUES (1, 42)", ())])
            assert result.outcome == "COMMITTED"
            wait_for(lambda: all(n.status()[3] >= result.replica.index for n in nodes.values()))
            primary.send("compact")
            assert primary.get().startswith("COMPACTED ")
        gateway = stack.enter_context(StudioServer(0, port, tcp))
        thread = threading.Thread(target=gateway.serve_forever)
        thread.start()
        stack.callback(thread.join)
        stack.callback(gateway.shutdown)
        if serve:
            print(gateway.origin, index, flush=True)
            input("Press Return to disconnect the standalone server. ")
            native.close()
            input("Press Return to stop the gateway and replicas. ")
            return
        from playwright.sync_api import expect, sync_playwright
        pw = stack.enter_context(sync_playwright())
        chrome = os.getenv("CHROME")
        options = {"executable_path": chrome} if chrome else {"channel": "chrome"}
        browser = pw.chromium.launch(chromium_sandbox=True, **options)
        stack.callback(browser.close)
        page = browser.new_page(viewport={"width": 1440, "height": 960})
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        page.on("console", lambda message: print(message.type, message.text))
        page.goto(gateway.origin)
        check(page, index)
        assert not errors, errors
        native.close()
        expect(page.locator("#connection")).to_have_text("SQL server unavailable", timeout=22000)
        assert not errors, errors


if __name__ == "__main__":
    run(Path(sys.argv[1]).resolve(), sys.argv[2:] == ["--serve"])
