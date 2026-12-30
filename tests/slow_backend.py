"""media_backend_mock behind a simulated Wi-Fi link, counting what a client does.

Each new connection and each reply costs one round trip, and all replies share
one bandwidth limit. On localhost none of these costs would show.
"""
import collections
import os
import pathlib
import sys
import threading
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import media_backend_mock  # noqa: E402

CHUNK = 16 * 1024


class Stats:
    def __init__(self):
        self.lock = threading.Lock()
        self.connections = 0
        self.requests = collections.Counter()


def make_server(host, port, round_trip=0.04, bytes_per_second=3_000_000):
    stats = Stats()
    link = threading.Lock()

    class Link:
        """wfile stand-in that sends no faster than the shared link."""

        def __init__(self, raw):
            self.raw = raw

        def write(self, data):
            for at in range(0, len(data), CHUNK):
                part = data[at:at + CHUNK]
                with link:
                    time.sleep(len(part) / bytes_per_second)
                self.raw.write(part)
            return len(data)

        def __getattr__(self, name):
            return getattr(self.raw, name)

    class SlowHandler(media_backend_mock.Handler):
        disable_nagle_algorithm = "NODELAY" in os.environ

        def setup(self):
            super().setup()
            with stats.lock:
                stats.connections += 1
            time.sleep(round_trip)
            self.wfile = Link(self.wfile)

        def reply(self, *args, **kwargs):
            with stats.lock:
                stats.requests[self.path] += 1
            time.sleep(round_trip)
            super().reply(*args, **kwargs)

        def log_message(self, *args):
            pass

    server = media_backend_mock.Server((host, port), SlowHandler)
    server.stats = stats
    return server
