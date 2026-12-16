"""Exercise Studio readiness failure paths with controlled child processes."""

import contextlib
import io
import subprocess
import sys
import unittest
from unittest.mock import patch

from studio_integration import launch_gateway, repo


class StudioStartupTests(unittest.TestCase):
    def run_child(self, source, expected_failure=None, deadline=4):
        processes = []
        spawn = subprocess.Popen

        def tracked_spawn(*args, **kwargs):
            process = spawn(*args, **kwargs)
            processes.append(process)
            return process

        output = io.StringIO()
        with patch("studio_integration.subprocess.Popen", side_effect=tracked_spawn):
            with contextlib.redirect_stderr(output):
                if expected_failure is None:
                    with launch_gateway([sys.executable, "-c", source], deadline) as port:
                        self.assertTrue(1 <= port <= 65535)
                else:
                    with self.assertRaisesRegex(Exception, expected_failure):
                        with launch_gateway([sys.executable, "-c", source], deadline):
                            self.fail("Unexpectedly ready")

        self.assertEqual(len(processes), 1)
        self.assertIsNotNone(processes[0].poll())
        if expected_failure:
            self.assertIn("command:", output.getvalue())
            self.assertIn("stdout:", output.getvalue())
        return output.getvalue()

    def test_delayed_endpoint_with_live_http(self):
        # An artificial delay exercises readiness without waiting for a race.
        self.run_child("""
import http.server, socketserver, time
class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        assert self.path == '/api/telemetry'
        data = b'{"connections": 1}'
        self.send_response(200)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)
with socketserver.TCPServer(('127.0.0.1', 0), Handler) as server:
    time.sleep(0.1)
    print(f'http://127.0.0.1:{server.server_address[1]}', flush=True)
    server.serve_forever()
""")

    def test_child_exits_early(self):
        output = self.run_child("import sys; sys.exit('startup error')", "closed stdout")
        self.assertIn("startup error", output)

    def test_foreign_endpoint(self):
        self.run_child("print('http://example.invalid:7410', flush=True)", "Invalid Studio gateway endpoint")

    def test_invalid_port(self):
        self.run_child("print('http://127.0.0.1:65536', flush=True)", "Invalid Studio gateway endpoint")

    def test_missing_announcement(self):
        self.run_child("import time; time.sleep(60)", "did not announce", deadline=0.5)

    def test_partial_announcement(self):
        output = self.run_child(
            "import time; print('http://127.0.0.1:', end='', flush=True); time.sleep(60)",
            "did not announce", deadline=1,
        )
        self.assertIn("http://127.0.0.1:", output)

    def test_http_readiness_rejects_unavailable_native_server(self):
        self.run_child(f"""
import sys
from unittest.mock import patch
sys.path.insert(0, {str(repo)!r})
from studio.server import StudioServer
with patch('studio.server.connect', side_effect=ConnectionRefusedError):
    with StudioServer(0, 1, []) as studio:
        print(studio.origin, flush=True)
        studio.serve_forever()
""", "readiness telemetry returned HTTP 503")

    def test_native_bind_does_not_resolve_hostname(self):
        result = subprocess.run([sys.executable, "-c", f"""
import socket, sys
sys.path.insert(0, {str(repo)!r})
from studio.server import StudioServer
def lookup(host):
    raise AssertionError('Unexpected hostname lookup: ' + host)
socket.getfqdn = lookup
with StudioServer(0, 1, []) as studio:
    assert studio.server_name == '127.0.0.1'
    assert studio.server_address == ('127.0.0.1', studio.server_port)
    assert 1 <= studio.server_port <= 65535
"""], capture_output=True, text=True, timeout=4)
        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
