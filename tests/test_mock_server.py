"""Tests for tools/mock_server.py. Needs no media and no FFmpeg."""
import json
import pathlib
import sys
import threading
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import mock_server  # noqa: E402


class MockServerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = mock_server.make_server("127.0.0.1", 0, api_key="k", quiet=True)
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()
        cls.base = f"http://127.0.0.1:{cls.server.server_port}"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()

    def get(self, path, **headers):
        request = urllib.request.Request(self.base + path, headers={"X-Api-Key": "k", **headers})
        try:
            with urllib.request.urlopen(request) as response:
                return response.status, response.read(), response.headers
        except urllib.error.HTTPError as error:
            with error:
                return error.code, error.read(), error.headers

    def json(self, path):
        status, body, _ = self.get(path)
        self.assertEqual(status, 200)
        return json.loads(body)

    def test_every_listed_title_has_details_and_playback(self):
        for section in self.json("/api/home")["sections"]:
            for item in section["items"]:
                title = self.json(f"/api/titles/{item['id']}")
                self.assertEqual(title["title"], item["title"])
                self.assertNotIn("stream", title)
                episodes = [e["id"] for s in title.get("seasons", []) for e in s["episodes"]]
                for episode in episodes or [""]:
                    self.assertIn("url", self.json(f"/api/titles/{item['id']}/playback?episode={episode}"))

    def test_search(self):
        items = self.json("/api/search?q=%C4%91%C3%A8n")["items"]  # "đèn"
        self.assertEqual([i["id"] for i in items], ["lantern-river"])
        self.assertEqual(self.json("/api/search?q=zzz")["items"], [])

    def test_missing_and_forbidden(self):
        for path in ("/", "/api/titles/nope", "/api/titles/harbor-nine/playback?episode=x",
                     "/media/none/master.m3u8", "/media/../mock_server.py", "/media/%2e%2e/mock_server.py"):
            self.assertEqual(self.get(path)[0], 404, path)
        self.assertEqual(self.get("/api/home", **{"X-Api-Key": "wrong"})[0], 401)

    def test_playlist_and_ranges(self):
        status, whole, headers = self.get("/media/ts/master.m3u8")
        self.assertEqual((status, headers["Content-Type"]), (200, "application/vnd.apple.mpegurl"))
        self.assertTrue(whole.startswith(b"#EXTM3U"))
        status, part, headers = self.get("/media/ts/master.m3u8", Range="bytes=1-3")
        self.assertEqual((status, part), (206, whole[1:4]))
        self.assertEqual(headers["Content-Range"], f"bytes 1-3/{len(whole)}")
        self.assertEqual(self.get("/media/ts/master.m3u8", Range="bytes=999999-")[0], 416)


if __name__ == "__main__":
    unittest.main()
