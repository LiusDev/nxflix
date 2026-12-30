"""Opens and seeks titles over a simulated Wi-Fi link: python3 tests/bench.py BINARY [RUNS]

Fails if a file is fetched twice or connections are not reused. Timings are
only reported. ROUND_TRIP_MS sets the link's delay (default 40).
"""
import os
import re
import statistics
import subprocess
import sys
import threading

import slow_backend

CASES = [("sample-movie", "-", "720"), ("sample-series", "s1e1", "720"), ("sample-series", "s1e2", "1080")]
RUNS = int(sys.argv[2]) if len(sys.argv) > 2 else 5
MAX_CONNECTIONS = 8
ROUND_TRIP = float(os.environ.get("ROUND_TRIP_MS", 40)) / 1000

for case in CASES:
    times, connections, requests, repeated = [], [], [], {}
    for _ in range(RUNS):
        server = slow_backend.make_server("127.0.0.1", 0, ROUND_TRIP)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        done = subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}", *case],
                              timeout=60, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        server.shutdown()
        line = done.stdout.strip()
        if done.returncode or "TIMED OUT" in line:
            sys.exit(f"{case}: exit {done.returncode} {line}")
        times.append([int(n) for n in re.findall(r"(\d+) ms", line)])
        connections.append(server.stats.connections)
        requests.append(sum(server.stats.requests.values()))
        repeated = {path: n for path, n in server.stats.requests.items() if n > 1}
    middle = [round(statistics.median(column)) for column in zip(*times)]
    print(f"{' '.join(case):24} resolved {middle[0]:5} ms  playing {middle[1]:5} ms  seek {middle[2]:5} ms  "
          f"connections {statistics.median(connections):.0f}  requests {statistics.median(requests):.0f}  repeated {repeated}",
          flush=True)
    if repeated or max(connections) > MAX_CONNECTIONS:
        sys.exit("FAIL: files fetched twice, or connections not reused")
