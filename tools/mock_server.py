#!/usr/bin/env python3
"""Fictional media server for local development. Standard library only.

    python3 tools/mock_server.py [--host 0.0.0.0] [--port 8080] [--api-key KEY]

The catalog always works. Streams play once tools/make_test_media.sh has
written tools/media/; until then, playlists are served but segments are 404.
"""
import argparse
import hmac
import json
import mimetypes
import pathlib
import sys
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MEDIA = pathlib.Path(__file__).resolve().parent / "media"

mimetypes.add_type("application/vnd.apple.mpegurl", ".m3u8")
mimetypes.add_type("video/mp2t", ".ts")
mimetypes.add_type("video/iso.segment", ".m4s")
mimetypes.add_type("text/vtt", ".vtt")

SUBTITLES = [
    {"url": "/media/subs/vie.vtt", "language": "vie", "title": "Tiếng Việt"},
    {"url": "/media/subs/eng.vtt", "language": "eng", "title": "English"},
]

# "stream" and "subtitles" stay on the server; the app only sees /playback.
TITLES = [
    {"id": "lantern-river", "type": "movie", "title": "Dòng Sông Đèn Lồng", "year": 2021,
     "description": "Một người lái đò tìm đường về nhà. (H.264, MPEG-TS, hai ngôn ngữ.)",
     "durationSeconds": 20, "stream": "media/ts/master.m3u8", "subtitles": SUBTITLES},
    {"id": "paper-moon-garage", "type": "movie", "title": "Paper Moon Garage", "year": 2023,
     "description": "Two mechanics repair a satellite. (HEVC, fMP4.)",
     "durationSeconds": 20, "stream": "media/fmp4/master.m3u8", "subtitles": []},
    {"id": "broken-reel", "type": "movie", "title": "The Broken Reel", "year": 2019,
     "description": "Its stream does not exist, so playing it shows an error.",
     "stream": "media/none/master.m3u8", "subtitles": []},
    {"id": "harbor-nine", "type": "series", "title": "Harbor Nine", "year": 2022,
     "description": "Night shifts at a very small port.",
     "seasons": [
         {"number": 1, "episodes": [
             {"id": "s1e1", "number": 1, "title": "Low Tide", "durationSeconds": 20,
              "stream": "media/ts/master.m3u8", "subtitles": SUBTITLES},
             {"id": "s1e2", "number": 2, "title": "The Red Buoy", "durationSeconds": 20,
              "stream": "media/fmp4/master.m3u8", "subtitles": SUBTITLES}]},
         {"number": 2, "episodes": [
             {"id": "s2e1", "number": 1, "title": "Fog Signal", "durationSeconds": 20,
              "stream": "media/ts/master.m3u8", "subtitles": []}]}]},
]

# Served when the generated file is absent, so URL handling can be tested.
PLACEHOLDER = {
    "ts/master.m3u8": """#EXTM3U
#EXT-X-VERSION:6
#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aud",NAME="Vietnamese",LANGUAGE="vie",DEFAULT=YES,URI="audio_vie.m3u8"
#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aud",NAME="English",LANGUAGE="eng",DEFAULT=NO,URI="audio_eng.m3u8"
#EXT-X-STREAM-INF:BANDWIDTH=3500000,RESOLUTION=1920x1080,CODECS="avc1.640028,mp4a.40.2",AUDIO="aud"
v1080.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=1500000,RESOLUTION=1280x720,CODECS="avc1.64001f,mp4a.40.2",AUDIO="aud"
v720.m3u8
""",
    "fmp4/master.m3u8": """#EXTM3U
#EXT-X-VERSION:7
#EXT-X-STREAM-INF:BANDWIDTH=1500000,RESOLUTION=1280x720,CODECS="hvc1.1.6.L93.B0,mp4a.40.2"
v720.m3u8
""",
    "ts/v720.m3u8": """#EXTM3U
#EXT-X-VERSION:3
#EXT-X-TARGETDURATION:4
#EXTINF:4.0,
v720_000.ts
#EXT-X-ENDLIST
""",
    "fmp4/v720.m3u8": """#EXTM3U
#EXT-X-VERSION:7
#EXT-X-TARGETDURATION:4
#EXT-X-MAP:URI="v720_init.mp4"
#EXTINF:4.0,
v720_000.m4s
#EXT-X-ENDLIST
""",
}


def public(item):
    return {k: v for k, v in item.items() if k not in ("stream", "subtitles", "seasons")}


def summary(title):
    return {k: title[k] for k in ("id", "type", "title", "year")}


def details(title):
    out = public(title)
    if "seasons" in title:
        out["seasons"] = [{"number": s["number"], "episodes": [public(e) for e in s["episodes"]]}
                          for s in title["seasons"]]
    return out


def find_playable(title, episode_id):
    if title["type"] == "movie":
        return title
    for season in title["seasons"]:
        for episode in season["episodes"]:
            if episode["id"] == episode_id:
                return episode
    return None


def api(path, query):
    """Returns a JSON-ready object, or None for 404."""
    parts = [urllib.parse.unquote(p) for p in path.split("/") if p]
    if parts == ["api", "home"]:
        return {"sections": [
            {"title": "Phim lẻ", "items": [summary(t) for t in TITLES if t["type"] == "movie"]},
            {"title": "Series", "items": [summary(t) for t in TITLES if t["type"] == "series"]}]}
    if parts == ["api", "search"]:
        wanted = query.get("q", [""])[0].casefold()
        return {"items": [summary(t) for t in TITLES if wanted in t["title"].casefold()]}
    if parts[:2] == ["api", "titles"] and len(parts) in (3, 4):
        title = next((t for t in TITLES if t["id"] == parts[2]), None)
        if title and len(parts) == 3:
            return details(title)
        if title and parts[3] == "playback":
            item = find_playable(title, query.get("episode", [""])[0])
            if item:
                return {"url": item["stream"], "title": item["title"], "subtitles": item["subtitles"]}
    return None


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    api_key = ""

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        if self.api_key and not hmac.compare_digest(
                self.headers.get("X-Api-Key", "").encode(), self.api_key.encode()):
            return self.reply(401, b"unauthorized", "text/plain")
        if url.path.startswith("/media/"):
            return self.media(urllib.parse.unquote(url.path[len("/media/"):]))
        body = api(url.path, urllib.parse.parse_qs(url.query))
        if body is None:
            return self.reply(404, b"not found", "text/plain")
        return self.reply(200, json.dumps(body, ensure_ascii=False).encode(), "application/json")

    def media(self, name):
        path = (MEDIA / name).resolve()
        if MEDIA not in path.parents:
            return self.reply(404, b"not found", "text/plain")
        kind = mimetypes.guess_type(name)[0] or "application/octet-stream"
        if path.is_file():
            data = path.read_bytes()
        elif name in PLACEHOLDER:
            data = PLACEHOLDER[name].encode()
        else:
            return self.reply(404, b"not found", "text/plain")

        start, end = self.byte_range(len(data))
        if start is None:
            return self.reply(200, data, kind)
        if start >= len(data) or end < start:
            return self.reply(416, b"", kind, {"Content-Range": f"bytes */{len(data)}"})
        return self.reply(206, data[start:end + 1], kind,
                          {"Content-Range": f"bytes {start}-{end}/{len(data)}"})

    def byte_range(self, size):
        """Handles 'bytes=a-' and 'bytes=a-b', which is all players send."""
        first, dash, last = self.headers.get("Range", "").replace("bytes=", "", 1).partition("-")
        if not dash or not first.isdigit() or (last and not last.isdigit()):
            return None, None
        return int(first), min(int(last), size - 1) if last else size - 1

    def reply(self, status, body, kind, extra=None):
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Accept-Ranges", "bytes")
        for name, value in (extra or {}).items():
            self.send_header(name, value)
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass  # players drop connections when they seek or stop


class Server(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 64  # HLS fans out into many simultaneous connections

    def handle_error(self, request, client_address):
        if not isinstance(sys.exc_info()[1], ConnectionError):  # a player hanging up is normal
            super().handle_error(request, client_address)


def make_server(host, port, api_key="", quiet=False):
    attrs = {"api_key": api_key}
    if quiet:
        attrs["log_message"] = lambda *args: None
    return Server((host, port), type("BoundHandler", (Handler,), attrs))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--host", default="127.0.0.1", help="use 0.0.0.0 to reach it from the Switch")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--api-key", default="")
    args = parser.parse_args()
    server = make_server(args.host, args.port, args.api_key)
    if not (MEDIA / "ts" / "master.m3u8").exists():
        print("No test media yet: run tools/make_test_media.sh to make streams playable.", file=sys.stderr)
    print(f"Serving on http://{args.host}:{server.server_port}", file=sys.stderr)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
