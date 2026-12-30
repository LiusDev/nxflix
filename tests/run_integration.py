"""Runs `<binary> <server url>` against a mock server on a free port.

With --backend first, uses tools/media_backend_mock.py instead of mock_server.py.
"""
import pathlib
import subprocess
import sys
import threading

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import media_backend_mock  # noqa: E402
import mock_server  # noqa: E402

command = sys.argv[1:]
if command[0] == "--backend":
    command = command[1:]
    server = media_backend_mock.make_server("127.0.0.1", 0, quiet=True)
else:
    server = mock_server.make_server("127.0.0.1", 0, api_key="test-key", quiet=True)
threading.Thread(target=server.serve_forever, daemon=True).start()
try:
    code = subprocess.run([*command, f"http://127.0.0.1:{server.server_port}"], timeout=60).returncode
finally:
    server.shutdown()
sys.exit(code)
