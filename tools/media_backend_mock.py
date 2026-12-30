#!/usr/bin/env python3
"""Local API/HLS/APNG media backend for personal-server development.

    python3 tools/make_test_media.sh  # once, requires FFmpeg
    python3 tools/media_backend_mock.py --host 127.0.0.1 --port 8091

Use --host 0.0.0.0 for LAN access. No request is forwarded to an external
service. All video and audio are synthetic and generated locally.

Implemented contracts:
- /api/home and /api/home?q=...
- /api/title/{slug} and /api/watch/{slug}
- /api/hls/{token}/master.m3u8 with video, audio and subtitle renditions
- fMP4/MPEG-TS media with byte ranges
- APNG raWa and post-IEND wrappers under /apng/{rawa,iend}/...

This is a standalone development fixture. It is not linked into the NRO.
With --replica DIR it instead serves a recorded route manifest, optional APNG
wrapping and measured response timing; no request is forwarded upstream.
"""
import argparse
import copy
import json
import pathlib
import re
import struct
import sys
import threading
import time
import urllib.parse
import unicodedata
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MEDIA = pathlib.Path(__file__).resolve().parent / "media"
HLS_TYPE = "application/vnd.apple.mpegurl"
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"

MOVIE = {
    "slug": "sample-movie",
    "title": {"vi": "Phim mẫu", "en": "Sample Movie"},
    "overview": {"vi": "Video synthetic để kiểm thử provider và proxy.",
                 "en": "Synthetic media for provider and proxy testing."},
    "mediaType": "movie",
    "year": 2026,
}
SERIES = {
    "slug": "sample-series",
    "title": {"vi": "Series mẫu", "en": "Sample Series"},
    "overview": {"vi": "Phim bộ synthetic với hai cách bọc APNG.",
                 "en": "Synthetic series covering both APNG layouts."},
    "mediaType": "tv",
    "year": 2026,
}


def summary(item):
    return {key: copy.deepcopy(value) for key, value in item.items() if key != "overview"}


def details(item):
    return copy.deepcopy(item)


def episode(season, number, layout):
    return {
        "season": season,
        "episode": number,
        "title": f"Sample S{season}E{number}",
        "runtime": 1,
        "sources": [{
            "label": f"Local {layout}",
            "url": f"/api/hls/{layout}-sample-series-s{season}e{number}/master.m3u8",
        }],
    }


EPISODES = [episode(1, 1, "iend"), episode(1, 2, "rawa"), episode(2, 1, "iend")]

MASTER = """#EXTM3U
#EXT-X-VERSION:7
#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aud",NAME="Vietnamese",LANGUAGE="vie",DEFAULT=YES,URI="audio_vie.m3u8"
#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aud",NAME="English",LANGUAGE="eng",DEFAULT=NO,URI="audio_eng.m3u8"
#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID="sub",NAME="Vietnamese",LANGUAGE="vie",URI="s0.m3u8"
#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID="sub",NAME="English",LANGUAGE="eng",URI="s1.m3u8"
#EXT-X-STREAM-INF:BANDWIDTH=1500000,RESOLUTION=1280x720,CODECS="hvc1.1.6.L93.B0,mp4a.40.2",AUDIO="aud",SUBTITLES="sub"
v720.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=3500000,RESOLUTION=1920x1080,CODECS="avc1.640028,mp4a.40.2",AUDIO="aud",SUBTITLES="sub"
v1080.m3u8
"""


def api(path, query):
    parts = [urllib.parse.unquote(part) for part in path.split("/") if part]
    if parts == ["api", "home"]:
        if "q" in query:
            wanted = query.get("q", [""])[0].casefold()
            items = [item for item in (MOVIE, SERIES)
                     if wanted in item["slug"].casefold() or
                     any(wanted in value.casefold() for value in item["title"].values())]
            return {"list": [summary(item) for item in items]}
        return {
            "top": [summary(MOVIE)],
            "newSeries": [summary(SERIES)],
            "newMovies": [summary(MOVIE)],
        }
    if parts == ["api", "title", MOVIE["slug"]]:
        return {"movie": details(MOVIE), "episodes": []}
    if parts == ["api", "title", SERIES["slug"]]:
        public_episodes = [{key: value for key, value in item.items() if key != "sources"}
                           for item in EPISODES]
        return {"movie": details(SERIES), "episodes": public_episodes}
    if parts == ["api", "watch", MOVIE["slug"]]:
        return {
            "movie": details(MOVIE),
            "sources": [{"label": "Local raWa", "url": "/api/hls/rawa-sample-movie/master.m3u8"}],
            "episodes": [],
        }
    if parts == ["api", "watch", SERIES["slug"]]:
        return {"movie": details(SERIES), "sources": [], "episodes": copy.deepcopy(EPISODES)}
    return None


def png_chunk(kind, payload):
    return (struct.pack(">I", len(payload)) + kind + payload +
            struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))


def wrap_apng(payload, layout):
    header = PNG_SIGNATURE + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0))
    if layout == "rawa":
        return header + png_chunk(b"acTL", struct.pack(">II", 1, 0)) + png_chunk(b"raWa", payload)
    if layout == "iend":
        return header + png_chunk(b"IEND", b"") + payload
    if layout == "plain":
        return payload
    raise ValueError("unknown APNG layout")


def media_path(name):
    if re.fullmatch(r"v720_(?:init\.mp4|\d{3}\.m4s)", name):
        return MEDIA / "fmp4" / name
    if re.fullmatch(r"(?:v720|v1080|audio_vie|audio_eng)_\d{3}\.ts", name):
        return MEDIA / "ts" / name
    return None


def rewrite_media_playlist(source, layout):
    """Routes local playlist URIs through the backend's /apng endpoint."""
    output = []
    for line in source.read_text().splitlines():
        if line.startswith("#EXT-X-MAP:"):
            match = re.search(r'URI="([^"]+)"', line)
            if match:
                name = pathlib.PurePosixPath(match.group(1)).name
                line = line.replace(match.group(1), f"/apng/{layout}/{name}")
        elif line and not line.startswith("#"):
            name = pathlib.PurePosixPath(line).name
            line = f"/apng/{layout}/{name}"
        output.append(line)
    return "\n".join(output) + "\n"


def hls(name, layout):
    if name == "master.m3u8":
        return MASTER.encode(), HLS_TYPE
    if name == "v720.m3u8":
        return rewrite_media_playlist(MEDIA / "fmp4" / "v720.m3u8", layout).encode(), HLS_TYPE
    if name in ("v1080.m3u8", "audio_vie.m3u8", "audio_eng.m3u8"):
        return rewrite_media_playlist(MEDIA / "ts" / name, "plain").encode(), HLS_TYPE
    if name in ("s0.m3u8", "s1.m3u8"):
        language = "vie" if name == "s0.m3u8" else "eng"
        body = (f"#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:20\n"
                f"#EXT-X-PLAYLIST-TYPE:VOD\n#EXTINF:20.0,\n{language}.vtt\n#EXT-X-ENDLIST\n")
        return body.encode(), HLS_TYPE
    if name in ("vie.vtt", "eng.vtt"):
        return (MEDIA / "subs" / name).read_bytes(), "text/vtt; charset=utf-8"
    raise FileNotFoundError(name)


def search_key(value):
    """Case- and accent-insensitive matching for the local catalog fixture."""
    folded = unicodedata.normalize("NFD", value.casefold()).replace("đ", "d")
    return "".join(character for character in folded if not unicodedata.combining(character))


def slug_key(value):
    return re.sub(r"[^a-z0-9]+", "-", search_key(value)).strip("-")


def qualify_assets(value, base):
    """Make local /assets/... references absolute on the artwork origin."""
    if not base:
        return value
    if isinstance(value, str):
        return base + value if value.startswith("/assets/") else value
    if isinstance(value, list):
        return [qualify_assets(item, base) for item in value]
    if isinstance(value, dict):
        return {key: qualify_assets(item, base) for key, item in value.items()}
    return value


class RecordedReplica:
    """Static media routes plus an optional generated, local catalog.

    The manifest is data, not a second backend implementation. Its origin is
    removed from playlist URLs so the player still contacts only this mock.
    """

    def __init__(self, directory, asset_base_url=""):
        self.root = pathlib.Path(directory).resolve()
        manifest = json.loads((self.root / "replica.json").read_text())
        self.origin = manifest.get("origin", "").encode()
        self.routes = manifest["routes"]
        self.profiles = manifest.get("profiles", {})
        self.asset_base_url = asset_base_url.rstrip("/")
        catalog_path = manifest.get("catalog")
        self.catalog = (json.loads((self.root / catalog_path).read_text())
                        if catalog_path else None)

    def route(self, url):
        if self.catalog is not None and (
                url.path in ("/api/home", "/api/home/genre", "/api/genres", "/api/search/suggest") or
                re.fullmatch(r"/api/(?:title|watch)/[^/]+", url.path)):
            return self.catalog_route(url)
        # A query is a different API operation; never return the unfiltered
        # home document for an unrecorded search.
        key = url.path + ("?" + url.query if url.query else "")
        return self.routes.get(key)

    def json_route(self, document, profile):
        headers = dict(self.routes["/api/home"].get("headers", {}))
        return {"json": document, "contentType": "application/json",
                "headers": headers, "profile": profile}

    @staticmethod
    def summary_document(movie):
        keys = ["_id", "slug", "backdrop", "country", "countryCode", "countrySlug",
                "genres", "maxRes", "mediaType", "overview", "poster", "score",
                "title", "updatedAt", "viDub", "viSubs", "votes", "year", "views"]
        if movie["mediaType"] == "tv":
            keys += ["epCount", "epTotal"]
        else:
            keys += ["maxHeight"]
        if "nextAir" in movie:
            keys.append("nextAir")
        return {key: copy.deepcopy(movie[key]) for key in keys if key in movie}

    @staticmethod
    def related_document(movie):
        document = copy.deepcopy(movie)
        if document["mediaType"] == "tv":
            document.pop("hlsUrl", None)
            document.pop("maxHeight", None)
        return document

    @staticmethod
    def title_movie(movie):
        document = copy.deepcopy(movie)
        if document["mediaType"] == "tv":
            document.pop("hlsUrl", None)
            document.pop("maxHeight", None)
        return document

    @staticmethod
    def watch_movie(movie):
        document = copy.deepcopy(movie)
        if document["mediaType"] == "tv":
            document.pop("hlsUrl", None)
            document.pop("maxHeight", None)
            document.pop("epCount", None)
        return document

    @staticmethod
    def episode_documents(entry, source):
        episodes = []
        for episode in entry["episodes"]:
            public = copy.deepcopy(episode)
            public["sources"] = [copy.deepcopy(source)]
            episodes.append(public)
        return episodes

    def catalog_route(self, url):
        parts = [urllib.parse.unquote(part) for part in url.path.split("/") if part]
        query = urllib.parse.parse_qs(url.query)
        if parts == ["api", "genres"]:
            counts = {name: 0 for name in self.catalog["home"].get("genres", [])}
            image = {}
            for entry in self.catalog["items"]:
                movie = entry["movie"]
                names = {name for values in movie["genres"].values() for name in values}
                for genre in names:
                    if genre in counts:
                        counts[genre] += 1
                        image.setdefault(genre, movie["backdrop"])
            genres = [{"name": name, "count": counts[name], "image": image[name]}
                      for name in counts if image.get(name)]
            return self.json_route({"genres": genres, "locale": "vi"}, "home")
        if parts == ["api", "home", "genre"]:
            wanted = slug_key(query.get("genre", [""])[0])
            matches = []
            for entry in self.catalog["items"]:
                movie = entry["movie"]
                names = [slug_key(name) for values in movie["genres"].values() for name in values]
                if wanted in names:
                    matches.append(entry)
            matches.sort(key=lambda entry: entry["movie"]["score"], reverse=True)
            return self.json_route(
                {"items": [self.summary_document(entry["movie"]) for entry in matches[:24]]},
                "home")
        if parts == ["api", "search", "suggest"]:
            wanted = search_key(query.get("q", [""])[0]).strip()
            matches = []
            if len(wanted) >= 2:
                for entry in self.catalog["items"]:
                    movie = entry["movie"]
                    searchable = search_key(" ".join([
                        movie["slug"], movie.get("search", ""),
                        *[str(value) for value in movie["title"].values()],
                    ]))
                    if wanted in searchable:
                        matches.append(movie)
            return self.json_route({
                "list": [{
                    "slug": movie["slug"],
                    "title": copy.deepcopy(movie["title"]),
                    "poster": copy.deepcopy(movie["poster"]),
                    "mediaType": movie["mediaType"],
                    "year": movie["year"],
                } for movie in matches[:10]],
            }, "search")
        if parts == ["api", "home"]:
            page = max(1, self.page_number(query))
            wanted = search_key(query.get("q", [""])[0]).strip()
            genre = slug_key(query.get("genre", [""])[0])
            country = slug_key(query.get("country", [""])[0])
            media_type = query.get("type", [""])[0]
            entries = []
            for entry in self.catalog["items"]:
                movie = entry["movie"]
                searchable = search_key(" ".join([
                    movie["slug"], movie.get("search", ""),
                    *[str(value) for value in movie["title"].values()],
                ]))
                genres = [slug_key(value) for values in movie["genres"].values()
                          for value in values]
                if wanted and wanted not in searchable:
                    continue
                if genre and genre not in genres:
                    continue
                if country and country != slug_key(movie["countrySlug"]):
                    continue
                if media_type and media_type != movie["mediaType"]:
                    continue
                entries.append(entry)
            total = len(entries)
            page_size = self.catalog["pageSize"]
            first = (page - 1) * page_size
            selected = entries[first:first + page_size]
            document = self.home_document()
            document.update({
                "list": [self.summary_document(entry["movie"]) for entry in selected],
                "more": first + page_size < total,
                "page": page,
                "total": total,
            })
            return self.json_route(document, "search" if query else "home")

        if len(parts) == 3 and parts[0] == "api" and parts[1] in ("title", "watch"):
            entry = next((item for item in self.catalog["items"]
                          if item["movie"]["slug"] == parts[2]), None)
            if entry is None:
                return None
            if parts[1] == "title":
                return self.json_route(self.title_document(entry), "title")
            return self.json_route(self.watch_document(entry), "watch")
        return None

    @staticmethod
    def page_number(query):
        try:
            return int(query.get("page", ["1"])[0])
        except (TypeError, ValueError):
            return 1

    def home_document(self):
        document = copy.deepcopy(self.catalog["home"])
        entries = self.catalog["items"]
        by_score = sorted(entries, key=lambda entry: entry["movie"]["score"], reverse=True)
        newest = sorted(entries, key=lambda entry: entry["movie"]["createdAt"], reverse=True)
        movies = [entry for entry in newest if entry["movie"]["mediaType"] == "movie"]
        series = [entry for entry in newest if entry["movie"]["mediaType"] == "tv"]
        hero = by_score[:5]
        show_meta = {
            entry["movie"]["slug"]: {"episodes": entry["movie"].get("epCount", len(entry["episodes"]))}
            for entry in entries if entry["movie"]["mediaType"] == "tv"
        }
        document.update({
            "top": [self.summary_document(entry["movie"]) for entry in by_score[:10]],
            "newMovies": [self.summary_document(entry["movie"]) for entry in movies[:12]],
            "newSeries": [self.summary_document(entry["movie"]) for entry in series[:12]],
            "hero": [self.summary_document(entry["movie"]) for entry in hero],
            "heroPreview": hero[0]["movie"]["backdrop"] if hero else "",
            "showMeta": show_meta,
        })
        return document

    def title_document(self, entry):
        document = copy.deepcopy(self.catalog["title"])
        movie = entry["movie"]
        related = [candidate for candidate in self.catalog["items"]
                   if candidate is not entry and any(
                       genre in candidate["movie"]["genres"]["vi"]
                       for genre in movie["genres"]["vi"])]
        related.sort(key=lambda candidate: candidate["movie"]["score"], reverse=True)
        source = {"kind": "other", "url": movie["hlsUrl"], "label": "Server 1"}
        document.update({
            "movie": self.title_movie(movie),
            "episodes": self.episode_documents(entry, source),
            "related": [self.related_document(candidate["movie"]) for candidate in related[:12]],
        })
        return document

    def watch_document(self, entry):
        document = copy.deepcopy(self.catalog["watch"])
        movie = entry["movie"]
        source = {"kind": "other", "url": movie["hlsUrl"], "label": "Server 1"}
        episodes = self.episode_documents(entry, source)
        document.update({
            "movie": self.watch_movie(movie),
            "episodes": episodes,
            "sources": [] if episodes else [source],
        })
        return document

    def read(self, route):
        if "json" in route:
            document = qualify_assets(route["json"], self.asset_base_url)
            return (json.dumps(document, ensure_ascii=False).encode(),
                    route["contentType"])
        body = (self.root / route["file"]).read_bytes()
        if route.get("stripOrigin") and self.origin:
            body = body.replace(self.origin, b"")
        layout = route.get("wrap")
        if layout:
            body = wrap_apng(body, layout)
        return body, route.get("contentType", "application/octet-stream")

    def profile(self, route):
        return self.profiles.get(route.get("profile", ""), {})


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        self.dispatch(False)

    def do_HEAD(self):
        self.dispatch(True)

    def dispatch(self, head):
        self.replica_profile = {}
        self.replica_headers = {}
        try:
            url = urllib.parse.urlsplit(self.path)
            replica = getattr(self.server, "replica", None)
            if replica is not None:
                route = replica.route(url)
                if route is None:
                    return self.reply(404, b"not found", "text/plain", head=head)
                body, kind = replica.read(route)
                self.replica_profile = replica.profile(route)
                self.replica_headers = route.get("headers", {})
                return self.ranged_reply(body, kind, head)
            parts = [urllib.parse.unquote(part) for part in url.path.split("/") if part]
            if parts[:2] == ["api", "hls"] and len(parts) == 4:
                token, name = parts[2], parts[3]
                layout = token.split("-", 1)[0]
                if layout not in ("rawa", "iend"):
                    return self.reply(404, b"not found", "text/plain", head=head)
                body, kind = hls(name, layout)
                return self.ranged_reply(body, kind, head)
            if parts[:2] == ["apng", "plain"] and len(parts) == 3:
                return self.apng(parts[2], "plain", head)
            if parts[:2] in (["apng", "rawa"], ["apng", "iend"]) and len(parts) == 3:
                return self.apng(parts[2], parts[1], head)
            body = api(url.path, urllib.parse.parse_qs(url.query))
            if body is None:
                return self.reply(404, b"not found", "text/plain", head=head)
            encoded = json.dumps(body, ensure_ascii=False).encode()
            return self.reply(200, encoded, "application/json", head=head)
        except (FileNotFoundError, ValueError):
            return self.reply(404, b"not found", "text/plain", head=head)

    def apng(self, name, layout, head):
        path = media_path(name)
        if path is None or not path.is_file():
            return self.reply(404, b"media is missing; run tools/make_test_media.sh", "text/plain", head=head)
        body = wrap_apng(path.read_bytes(), layout)
        kind = "application/octet-stream" if layout == "plain" else "image/apng"
        return self.ranged_reply(body, kind, head)

    def ranged_reply(self, body, kind, head):
        header = self.headers.get("Range", "")
        if not header:
            return self.reply(200, body, kind, head=head)
        match = re.fullmatch(r"bytes=(\d*)-(\d*)", header.replace(" ", ""))
        if not match or (not match.group(1) and not match.group(2)):
            return self.reply(416, b"", kind, head=head)
        if not match.group(1):
            count = int(match.group(2))
            if count == 0:
                return self.reply(416, b"", kind, head=head)
            first = max(0, len(body) - count)
        else:
            first = int(match.group(1))
        last = len(body) - 1 if not match.group(2) else min(int(match.group(2)), len(body) - 1)
        if first >= len(body) or last < first:
            return self.reply(416, b"", kind, {"Content-Range": f"bytes */{len(body)}"}, head)
        extra = {"Content-Range": f"bytes {first}-{last}/{len(body)}"}
        return self.reply(206, body[first:last + 1], kind, extra, head)

    def reply(self, status, body, kind, extra=None, head=False):
        profile = getattr(self, "replica_profile", {})
        delay = float(profile.get("ttfbSeconds", 0))
        if delay > 0:
            time.sleep(delay)
        recorded = getattr(self, "replica_headers", {})
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Accept-Ranges", "bytes")
        if "Cache-Control" not in recorded:
            self.send_header("Cache-Control", "no-store")
        for name, value in {**recorded, **(extra or {})}.items():
            self.send_header(name, value)
        self.end_headers()
        if head:
            return
        speed = float(profile.get("bytesPerSecond", 0))
        try:
            for at in range(0, len(body), 64 * 1024):
                part = body[at:at + 64 * 1024]
                self.wfile.write(part)
                if speed > 0:
                    time.sleep(len(part) / speed)
        except (BrokenPipeError, ConnectionResetError):
            pass


class Server(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 64  # HLS fans out into many simultaneous connections

    def handle_error(self, request, client_address):
        if not isinstance(sys.exc_info()[1], ConnectionError):
            super().handle_error(request, client_address)


def make_server(host, port, quiet=False, replica=None, asset_base_url=""):
    attrs = {"disable_nagle_algorithm": replica is not None}
    if quiet:
        attrs["log_message"] = lambda *args: None
    server = Server((host, port), type("BoundMediaHandler", (Handler,), attrs))
    server.replica = (RecordedReplica(replica, asset_base_url) if replica else None)
    return server


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--host", default="127.0.0.1", help="use 0.0.0.0 for Switch/LAN access")
    parser.add_argument("--port", type=int, default=8091)
    parser.add_argument("--replica", help="directory containing replica.json and recorded media")
    parser.add_argument("--asset-base-url", default="",
                        help="separate artwork origin, for example http://192.168.1.20:8092; "
                             "also starts that server on the given port")
    args = parser.parse_args()
    asset_server = None
    asset_base_url = args.asset_base_url.rstrip("/")
    if asset_base_url:
        if not args.replica:
            parser.error("--asset-base-url requires --replica")
        parsed = urllib.parse.urlsplit(asset_base_url)
        if parsed.scheme != "http" or not parsed.hostname or parsed.path not in ("", "/"):
            parser.error("--asset-base-url must be an http origin with optional port")
        asset_port = parsed.port or 80
        asset_server = make_server(args.host, asset_port, replica=args.replica)
        threading.Thread(target=asset_server.serve_forever, daemon=True).start()
        print(f"Artwork origin: {asset_base_url}", file=sys.stderr)
    server = make_server(args.host, args.port, replica=args.replica, asset_base_url=asset_base_url)
    if args.replica:
        print(f"Recorded backend replica: {pathlib.Path(args.replica).resolve()}", file=sys.stderr)
    elif not (MEDIA / "fmp4" / "v720_init.mp4").is_file():
        print("Media missing: run tools/make_test_media.sh first.", file=sys.stderr)
    print(f"Media backend mock: http://{args.host}:{server.server_port}", file=sys.stderr)
    if not args.replica:
        print("Catalog: /api/home; movie: sample-movie; series: sample-series", file=sys.stderr)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        if asset_server:
            asset_server.shutdown()
            asset_server.server_close()


if __name__ == "__main__":
    main()
