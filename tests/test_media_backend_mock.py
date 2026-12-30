"""Contract tests for the standalone media backend development server."""
import json
import pathlib
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import media_backend_mock as mock  # noqa: E402


class MediaBackendMockTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = mock.make_server("127.0.0.1", 0, quiet=True)
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()
        cls.base = f"http://127.0.0.1:{cls.server.server_port}"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()

    def get(self, path, method="GET", **headers):
        request = urllib.request.Request(self.base + path, method=method, headers=headers)
        try:
            with urllib.request.urlopen(request) as response:
                return response.status, response.read(), response.headers
        except urllib.error.HTTPError as error:
            with error:
                return error.code, error.read(), error.headers

    def test_api_shape_and_search(self):
        status, body, _ = self.get("/api/home")
        self.assertEqual(status, 200)
        home = json.loads(body)
        self.assertEqual(home["top"][0]["slug"], "sample-movie")
        self.assertEqual(home["newSeries"][0]["mediaType"], "tv")
        self.assertEqual(len(json.loads(self.get("/api/home?q=sample")[1])["list"]), 2)

        movie = json.loads(self.get("/api/title/sample-movie")[1])
        self.assertEqual(movie["movie"]["mediaType"], "movie")
        watch = json.loads(self.get("/api/watch/sample-movie")[1])
        self.assertEqual(watch["sources"][0]["url"], "/api/hls/rawa-sample-movie/master.m3u8")

        series = json.loads(self.get("/api/title/sample-series")[1])
        self.assertEqual(series["episodes"][0]["season"], 1)
        episodes = json.loads(self.get("/api/watch/sample-series")[1])["episodes"]
        self.assertEqual(episodes[0]["sources"][0]["url"], "/api/hls/iend-sample-series-s1e1/master.m3u8")

    def require_media(self):
        if not (mock.MEDIA / "fmp4" / "v720_init.mp4").is_file():
            self.skipTest("run tools/make_test_media.sh for media contract tests")

    def test_master_renditions_and_playlist_rewriting(self):
        self.require_media()
        status, master, headers = self.get("/api/hls/rawa-sample-movie/master.m3u8")
        self.assertEqual((status, headers["Content-Type"]), (200, mock.HLS_TYPE))
        self.assertIn(b'TYPE=AUDIO', master)
        self.assertIn(b'TYPE=SUBTITLES', master)
        self.assertIn(b"v720.m3u8", master)
        self.assertIn(b"v1080.m3u8", master)

        variant = self.get("/api/hls/rawa-sample-movie/v720.m3u8")[1]
        self.assertIn(b'/apng/rawa/v720_init.mp4', variant)
        self.assertIn(b"/apng/rawa/v720_000.m4s", variant)
        high = self.get("/api/hls/iend-sample-series-s1e1/v1080.m3u8")[1]
        self.assertIn(b"/apng/plain/v1080_000.ts", high)
        self.assertIn(b"vie.vtt", self.get("/api/hls/rawa-sample-movie/s0.m3u8")[1])
        self.assertTrue(self.get("/api/hls/rawa-sample-movie/vie.vtt")[1].startswith(b"WEBVTT"))

    def test_both_apng_layouts_ranges_and_head(self):
        self.require_media()
        init = (mock.MEDIA / "fmp4" / "v720_init.mp4").read_bytes()
        status, rawa, headers = self.get("/apng/rawa/v720_init.mp4")
        self.assertEqual((status, headers["Content-Type"]), (200, "image/apng"))
        self.assertIn(b"raWa", rawa)
        self.assertIn(init, rawa)
        self.assertTrue(rawa.startswith(mock.PNG_SIGNATURE))

        segment = (mock.MEDIA / "fmp4" / "v720_000.m4s").read_bytes()
        status, iend, _ = self.get("/apng/iend/v720_000.m4s")
        self.assertEqual(status, 200)
        self.assertTrue(iend.endswith(segment))
        self.assertIn(b"IEND", iend)

        status, part, headers = self.get("/apng/rawa/v720_init.mp4", Range="bytes=0-63")
        self.assertEqual((status, part), (206, rawa[:64]))
        self.assertEqual(headers["Content-Range"], f"bytes 0-63/{len(rawa)}")
        status, empty, headers = self.get("/apng/rawa/v720_init.mp4", method="HEAD")
        self.assertEqual((status, empty, headers["Content-Length"]), (200, b"", str(len(rawa))))

        plain = self.get("/apng/plain/v1080_000.ts")
        self.assertEqual(plain[0], 200)
        self.assertEqual(plain[1], (mock.MEDIA / "ts" / "v1080_000.ts").read_bytes())

    def test_missing_title_and_media(self):
        self.assertEqual(self.get("/api/title/not-found")[0], 404)
        self.assertEqual(self.get("/api/hls/rawa-sample-movie/not-found.m3u8")[0], 404)
        self.assertEqual(self.get("/apng/rawa/not-found.m4s")[0], 404)


class RecordedReplicaTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        root = pathlib.Path(cls.temp.name)
        (root / "home.json").write_bytes(b'{"top":[],"newSeries":[],"newMovies":[]}\n')
        (root / "search.json").write_bytes(b'{"list":[]}\n')
        (root / "master.m3u8").write_text(
            "#EXTM3U\nhttps://backend.invalid/apng/recorded\n")
        (root / "segment.m4s").write_bytes(b"recorded-media")
        manifest = {
            "origin": "https://backend.invalid",
            "profiles": {"instant": {"ttfbSeconds": 0, "bytesPerSecond": 0}},
            "routes": {
                "/api/home": {"file": "home.json", "contentType": "application/json"},
                "/api/home?q=sample": {"file": "search.json", "contentType": "application/json"},
                "/api/hls/token/master.m3u8": {
                    "file": "master.m3u8", "contentType": mock.HLS_TYPE,
                    "stripOrigin": True, "profile": "instant",
                },
                "/apng/token": {
                    "file": "segment.m4s", "contentType": "image/png", "wrap": "rawa",
                    "headers": {"Cache-Control": "public, max-age=604800"},
                },
            },
        }
        (root / "replica.json").write_text(json.dumps(manifest))
        cls.server = mock.make_server("127.0.0.1", 0, quiet=True, replica=root)
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()
        cls.base = f"http://127.0.0.1:{cls.server.server_port}"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.temp.cleanup()

    def get(self, path, **headers):
        request = urllib.request.Request(self.base + path, headers=headers)
        try:
            with urllib.request.urlopen(request) as response:
                return response.status, response.read(), response.headers
        except urllib.error.HTTPError as error:
            with error:
                return error.code, error.read(), error.headers

    def test_recorded_routes_origin_rewriting_and_query_matching(self):
        self.assertEqual(json.loads(self.get("/api/home")[1]), {"top": [], "newSeries": [], "newMovies": []})
        self.assertEqual(json.loads(self.get("/api/home?q=sample")[1]), {"list": []})
        self.assertEqual(self.get("/api/home?q=unrecorded")[0], 404)
        status, master, headers = self.get("/api/hls/token/master.m3u8")
        self.assertEqual((status, headers["Content-Type"]), (200, mock.HLS_TYPE))
        self.assertNotIn(b"backend.invalid", master)
        self.assertIn(b"\n/apng/recorded\n", master)

    def test_recorded_apng_range_and_cache_headers(self):
        status, body, headers = self.get("/apng/token", Range="bytes=0-63")
        self.assertEqual(status, 206)
        self.assertTrue(body.startswith(mock.PNG_SIGNATURE))
        self.assertEqual(headers["Cache-Control"], "public, max-age=604800")
        self.assertEqual(headers["Content-Range"], f"bytes 0-63/{len(mock.wrap_apng(b'recorded-media', 'rawa'))}")


class ExpandedCatalogTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        root = pathlib.Path(cls.temp.name)

        def item(slug, title, media_type, genre="Drama"):
            movie = {
                "_id": slug,
                "slug": slug,
                "title": {"vi": title, "en": title},
                "search": f"{slug} {title}",
                "genres": {"vi": [genre], "en": [genre]},
                "countrySlug": "local",
                "mediaType": media_type,
                "score": 8.5,
                "createdAt": "2026-01-01T00:00:00Z",
                "updatedAt": "2026-01-02T00:00:00Z",
                "backdrop": f"/assets/{slug}.png",
                "poster": {"vi": f"/assets/{slug}.png"},
                "hlsUrl": "/api/hls/local/master.m3u8",
                "maxRes": "1080p",
                "overview": {"vi": "Mô tả đầy đủ", "en": "Full description"},
                "votes": 100,
                "views": 1000,
                "year": 2026,
                "viDub": False,
                "viSubs": True,
            }
            if media_type == "tv":
                movie.update({"epCount": 1, "epTotal": 3, "nextAir": "2027-01-10"})
            episodes = ([{
                "season": 1, "episode": 1, "title": "Pilot", "overview": "Tập mở đầu",
                "still": f"/assets/{slug}.png", "stills": [f"/assets/{slug}.png"],
                "runtime": 45, "score": 7.5, "airDate": "2026-01-01", "sources": [],
            }] if media_type == "tv" else [])
            return {"movie": movie, "episodes": episodes}

        catalog = {
            "pageSize": 2,
            "home": {"locale": "vi", "genres": ["Drama"], "resume": []},
            "title": {
                "playable": True, "locale": "vi",
                "languages": {"audio": ["vie"], "subtitles": ["vie"]},
                "catalog": "local",
                "watch": {"seconds": 0, "views": 0, "plays": 0, "completed": 0, "rate": None},
            },
            "watch": {"locale": "vi"},
            "items": [item("one", "Chân Trừu", "movie"),
                      item("two", "Second Story", "movie"),
                      item("three", "Third Story", "tv")],
        }
        (root / "catalog.json").write_text(json.dumps(catalog, ensure_ascii=False))
        (root / "placeholder.webp").write_bytes(b"RIFF" + b"\x00" * 68)
        (root / "segment.m4s").write_bytes(b"video bytes")
        manifest = {
            "catalog": "catalog.json",
            "profiles": {},
            "routes": {
                "/api/home": {"file": "unused.json", "headers": {"Cache-Control": "no-store"}},
                "/tt/token": {"file": "placeholder.webp", "contentType": "image/webp",
                              "headers": {"x-content-type-options": "nosniff"}},
                "/tt/video": {"file": "segment.m4s", "contentType": "image/png", "wrap": "iend"},
            },
        }
        (root / "replica.json").write_text(json.dumps(manifest))
        cls.root = root
        cls.server = mock.make_server("127.0.0.1", 0, quiet=True, replica=root,
                                      asset_base_url="http://art.example:8092")
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()
        cls.base = f"http://127.0.0.1:{cls.server.server_port}"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.temp.cleanup()

    def get(self, path):
        request = urllib.request.Request(self.base + path)
        try:
            with urllib.request.urlopen(request) as response:
                return response.status, json.loads(response.read())
        except urllib.error.HTTPError as error:
            with error:
                return error.code, error.read()

    def test_rich_metadata_search_and_pagination(self):
        status, home = self.get("/api/home")
        self.assertEqual(status, 200)
        self.assertEqual((home["total"], home["page"], home["more"]), (3, 1, True))
        self.assertEqual(len(home["list"]), 2)
        self.assertEqual(len(home["top"]), 3)
        first = home["list"][0]
        self.assertEqual(first["poster"]["vi"], "http://art.example:8092/assets/one.png")
        self.assertEqual(first["backdrop"], "http://art.example:8092/assets/one.png")
        self.assertGreater(first["score"], 0)
        self.assertGreater(first["votes"], 0)
        self.assertGreater(first["views"], 0)
        self.assertTrue(first["overview"]["vi"])
        self.assertEqual(home["showMeta"]["three"]["episodes"], 1)

        _, last = self.get("/api/home?page=2")
        self.assertEqual(([item["slug"] for item in last["list"]], last["more"]), (["three"], False))
        series = last["list"][0]
        self.assertEqual((series["epCount"], series["epTotal"], series["nextAir"]), (1, 3, "2027-01-10"))
        self.assertNotIn("hlsUrl", series)
        self.assertNotIn("tmdbId", series)
        self.assertEqual(self.get("/api/home?page=3")[1]["list"], [])
        _, found = self.get("/api/home?q=chan%20truu")
        self.assertEqual([item["slug"] for item in found["list"]], ["one"])
        _, filtered = self.get("/api/home?genre=Drama&type=movie")
        self.assertEqual(filtered["total"], 2)
        # The API filters by `type`; `mediaType` is not a list filter.
        self.assertEqual(self.get("/api/home?genre=Drama&mediaType=movie")[1]["total"], 3)

    def test_relative_artwork_by_default(self):
        server = mock.make_server("127.0.0.1", 0, quiet=True, replica=self.root)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            with urllib.request.urlopen(f"http://127.0.0.1:{server.server_port}/api/home") as response:
                home = json.loads(response.read())
            self.assertTrue(home["list"][0]["poster"]["vi"].startswith("/assets/"))
            self.assertTrue(home["list"][0]["backdrop"].startswith("/assets/"))
        finally:
            server.shutdown()
            server.server_close()

    def test_homepage_genres_and_suggestions(self):
        _, genres = self.get("/api/genres")
        self.assertEqual(genres["locale"], "vi")
        self.assertEqual(genres["genres"], [{
            "name": "Drama", "count": 3,
            "image": "http://art.example:8092/assets/one.png",
        }])
        _, shelf = self.get("/api/home/genre?genre=Drama")
        self.assertEqual(len(shelf["items"]), 3)
        self.assertNotIn("hlsUrl", shelf["items"][0])
        _, suggestions = self.get("/api/search/suggest?q=chan")
        self.assertEqual(len(suggestions["list"]), 1)
        item = suggestions["list"][0]
        self.assertEqual(sorted(item), ["mediaType", "poster", "slug", "title", "year"])
        self.assertEqual(item["poster"]["vi"], "http://art.example:8092/assets/one.png")
        self.assertEqual(self.get("/api/search/suggest?q=c")[1]["list"], [])

    def test_placeholder_webp_get_range_and_head(self):
        with urllib.request.urlopen(self.base + "/tt/token") as response:
            self.assertEqual((response.status, response.headers["Content-Type"],
                              response.headers["x-content-type-options"], len(response.read())),
                             (200, "image/webp", "nosniff", 72))
        request = urllib.request.Request(self.base + "/tt/token", headers={"Range": "bytes=0-9"})
        with urllib.request.urlopen(request) as response:
            self.assertEqual((response.status, response.headers["Content-Range"], len(response.read())),
                             (206, "bytes 0-9/72", 10))
        request = urllib.request.Request(self.base + "/tt/token", method="HEAD")
        with urllib.request.urlopen(request) as response:
            self.assertEqual((response.status, response.headers["Content-Length"]),
                             (200, "72"))

    def test_wrapped_segment_is_a_png_followed_by_video(self):
        with urllib.request.urlopen(self.base + "/tt/video") as response:
            body = response.read()
            self.assertEqual(response.headers["Content-Type"], "image/png")
        self.assertTrue(body.startswith(b"\x89PNG\r\n\x1a\n"))
        self.assertEqual(body.split(b"IEND", 1)[1][4:], b"video bytes")

    def test_every_title_and_watch_route_uses_local_media(self):
        _, title = self.get("/api/title/three")
        self.assertEqual(title["movie"]["slug"], "three")
        self.assertEqual((title["movie"]["epCount"], title["movie"]["epTotal"]), (1, 3))
        self.assertNotIn("hlsUrl", title["movie"])
        episode = title["episodes"][0]
        self.assertEqual(episode["title"], "Pilot")
        self.assertEqual(episode["sources"][0]["url"], "/api/hls/local/master.m3u8")
        self.assertEqual(episode["still"], "http://art.example:8092/assets/three.png")
        self.assertEqual(episode["stills"], ["http://art.example:8092/assets/three.png"])
        self.assertEqual(title["languages"]["audio"], ["vie"])
        self.assertEqual(title["catalog"], "local")
        self.assertEqual(title["watch"]["rate"], None)
        _, watch = self.get("/api/watch/three")
        self.assertEqual(watch["sources"], [])
        self.assertNotIn("epCount", watch["movie"])
        self.assertEqual(watch["movie"]["epTotal"], 3)
        self.assertEqual(watch["movie"]["nextAir"], "2027-01-10")
        self.assertEqual(watch["episodes"][0]["sources"][0]["url"],
                         "/api/hls/local/master.m3u8")
        _, movie = self.get("/api/watch/one")
        self.assertEqual(movie["sources"][0]["url"], "/api/hls/local/master.m3u8")
        self.assertEqual(self.get("/api/title/missing")[0], 404)


if __name__ == "__main__":
    unittest.main()
