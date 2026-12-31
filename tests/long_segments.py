"""Plays a stream shaped like a real recording: `python3 tests/long_segments.py BINARY`

20-second fMP4 segments with a single key frame each, wrapped in PNG, and one
variant per audio codec that all name the same video, in two sizes. FFmpeg cannot seek in such
segments itself. The media is generated here, and served by the replica mode of
tools/media_backend_mock.py. Needs ffmpeg.
"""
import collections
import json
import pathlib
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import media_backend_mock  # noqa: E402

AUDIO = [("aac", "eng", 440), ("aac", "vie", 880), ("ac3", "eng", 440), ("eac3", "vie", 880)]
SECONDS = 80


def generate(root):
    hls = ["-f", "hls", "-hls_time", "20", "-hls_playlist_type", "vod", "-hls_segment_type", "fmp4"]
    video = [["-f", "lavfi", "-i", f"testsrc2=s={size}:r=24:d={SECONDS}", "-c:v", "libx264", "-preset", "ultrafast",
              "-bf", "2", "-g", "480", "-keyint_min", "480", "-sc_threshold", "0", "-pix_fmt", "yuv420p"]
             for size in ("320x180", "640x360")]
    jobs = video[:1]
    jobs += [["-f", "lavfi", "-i", f"sine=f={tone}:r=48000:d={SECONDS}", "-ac", "2", "-c:a", codec]
             for codec, _, tone in AUDIO]
    jobs += video[1:]
    running = []
    for index, job in enumerate(jobs):
        folder = root / f"t{index}"
        folder.mkdir()
        running.append(subprocess.Popen(["ffmpeg", "-v", "error", "-nostdin", *job, *hls, "index.m3u8"], cwd=folder))
    if any([process.wait() for process in running]):
        sys.exit("ffmpeg failed")

    routes = {}

    def add(path, name, kind, wrap=None):
        routes[path] = {"file": name, "contentType": kind}
        if wrap:
            routes[path]["wrap"] = wrap

    for index in range(len(jobs)):
        playlist = (root / f"t{index}/index.m3u8").read_text().replace('URI="', f'URI="/apng/t{index}/')
        lines = [line if line.startswith("#") or not line else f"/apng/t{index}/{line}" for line in playlist.split("\n")]
        (root / f"t{index}.m3u8").write_text("\n".join(lines))
        add(f"/api/hls/m/t{index}.m3u8", f"t{index}.m3u8", media_backend_mock.HLS_TYPE)
        for file in (root / f"t{index}").iterdir():
            if file.suffix != ".m3u8":
                add(f"/apng/t{index}/{file.name}", f"t{index}/{file.name}", "image/png", "rawa")
    master = ["#EXTM3U"]
    for index, (codec, language, _) in enumerate(AUDIO, 1):
        master.append(f'#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="{codec}",NAME="{language}",LANGUAGE="{language}",URI="t{index}.m3u8"')
    for index, language in enumerate(("vie", "eng")):
        master.append(f'#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID="s",NAME="{language}",LANGUAGE="{language}",URI="s{index}.m3u8"')
        (root / f"s{index}.m3u8").write_text(f"#EXTM3U\n#EXTINF:{SECONDS},\n/s{index}.vtt\n#EXT-X-ENDLIST\n")
        (root / f"s{index}.vtt").write_text(f"WEBVTT\n\n00:00.000 --> 01:20.000\n{language}\n")
        add(f"/api/hls/m/s{index}.m3u8", f"s{index}.m3u8", media_backend_mock.HLS_TYPE)
        add(f"/s{index}.vtt", f"s{index}.vtt", "text/vtt")
    for codec in ("aac", "ac3", "eac3"):
        master += [f'#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=320x180,AUDIO="{codec}"', "t0.m3u8"]
        master += [f'#EXT-X-STREAM-INF:BANDWIDTH=9000000,RESOLUTION=640x360,AUDIO="{codec}"', "t5.m3u8"]
    (root / "master.m3u8").write_text("\n".join(master) + "\n")
    add("/api/hls/m/master.m3u8", "master.m3u8", media_backend_mock.HLS_TYPE)
    # The same film with as many tracks as some have
    many = ["#EXTM3U"]
    for index in range(62):
        language = {40: "eng", 50: "vie"}.get(index, f"q{chr(97 + index // 26)}{chr(97 + index % 26)}")
        source = 1 + index % 2
        name = "Twin" if index in (5, 6) else f"Audio {index}"
        many.append(f'#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="a",NAME="{name}",LANGUAGE="{language}",URI="a{index}.m3u8"')
        (root / f"a{index}.m3u8").write_text((root / f"t{source}.m3u8").read_text().replace(f"/t{source}/", f"/a{index}/"))
        add(f"/api/hls/many/a{index}.m3u8", f"a{index}.m3u8", media_backend_mock.HLS_TYPE)
        for file in (root / f"t{source}").iterdir():
            if file.suffix != ".m3u8":
                add(f"/apng/a{index}/{file.name}", f"t{source}/{file.name}", "image/png", "rawa")
    for index in range(66):
        language = {30: "eng", 60: "vie"}.get(index, f"q{chr(97 + index // 26)}{chr(97 + index % 26)}")
        many.append(f'#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID="s",NAME="Text {index}",LANGUAGE="{language}",URI="s{index}.m3u8"')
        (root / f"w{index}.m3u8").write_text(f"#EXTM3U\n#EXTINF:{SECONDS},\n/w{index}.vtt\n#EXT-X-ENDLIST\n")
        (root / f"w{index}.vtt").write_text(f"WEBVTT\n\n00:00.000 --> 01:20.000\ntext {index}\n")
        add(f"/api/hls/many/s{index}.m3u8", f"w{index}.m3u8", media_backend_mock.HLS_TYPE)
        if index != 9:  # a missing file
            add(f"/w{index}.vtt", f"w{index}.vtt", "text/vtt")
    many += ['#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=320x180,AUDIO="a",SUBTITLES="s"', "t0.m3u8"]
    (root / "many.m3u8").write_text("\n".join(many) + "\n")
    add("/api/hls/many/master.m3u8", "many.m3u8", media_backend_mock.HLS_TYPE)
    add("/api/hls/many/t0.m3u8", "t0.m3u8", media_backend_mock.HLS_TYPE)
    (root / "watch_many.json").write_text(json.dumps(
        {"movie": {"slug": "many", "title": "Many", "mediaType": "movie"}, "sources": [{"url": "/api/hls/many/master.m3u8"}]}))
    for path in ("/api/watch/many", "/api/title/many"):
        add(path, "watch_many.json", "application/json")
    # A server that refuses: the first source's second segment, or every segment, is a picture
    (root / "no.webp").write_bytes(b"RIFF\x40\0\0\0WEBPVP8X" + bytes(56))
    add("/no.webp", "no.webp", "image/webp")
    video = (root / "t0.m3u8").read_text().split("\n")
    segments = [index for index, line in enumerate(video) if line and not line.startswith("#")]
    for name, refused in (("late", segments[1:]), ("never", segments)):
        lines = ["/no.webp" if index in refused else line for index, line in enumerate(video)]
        (root / f"{name}.m3u8").write_text("\n".join(lines))
        add(f"/api/hls/{name}/v.m3u8", f"{name}.m3u8", media_backend_mock.HLS_TYPE)
        (root / f"{name}-master.m3u8").write_text("\n".join(
            ["#EXTM3U", *(line.replace('URI="t', 'URI="/api/hls/m/t') for line in master[1:3]),
             '#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=320x180,AUDIO="aac"', "v.m3u8"]) + "\n")
        add(f"/api/hls/{name}/master.m3u8", f"{name}-master.m3u8", media_backend_mock.HLS_TYPE)
    # Refused from the initialization segment on, so already while the app looks ahead
    (root / "init.m3u8").write_text("\n".join(
        '#EXT-X-MAP:URI="/no.webp"' if line.startswith("#EXT-X-MAP") else line for line in video))
    (root / "init-master.m3u8").write_text((root / "never-master.m3u8").read_text())
    add("/api/hls/init/v.m3u8", "init.m3u8", media_backend_mock.HLS_TYPE)
    add("/api/hls/init/master.m3u8", "init-master.m3u8", media_backend_mock.HLS_TYPE)
    for name, sources in (("init", ("init",)), ("late", ("late", "never", "m")), ("never", ("never", "never"))):
        (root / f"watch_{name}.json").write_text(json.dumps(
            {"movie": {"slug": name, "title": name, "mediaType": "movie"},
             "sources": [{"url": f"/api/hls/{source}/master.m3u8"} for source in sources]}))
        for path in (f"/api/watch/{name}", f"/api/title/{name}"):
            add(path, f"watch_{name}.json", "application/json")
    # A series of four-second episodes with the tracks in another order each time
    short = root / "short"
    short.mkdir()
    make = ["ffmpeg", "-v", "error", "-nostdin"]
    encode = ["-t", "4", *hls[:2], "-hls_time", "2", "-hls_playlist_type", "vod"]
    subprocess.run([*make, "-f", "lavfi", "-i", "testsrc2=s=320x180:r=24", "-c:v", "libx264", "-preset", "ultrafast",
                    "-g", "48", "-pix_fmt", "yuv420p", *encode, "v.m3u8"], cwd=short, check=True)
    subprocess.run([*make, "-f", "lavfi", "-i", "sine=f=440:r=48000", "-ac", "2", "-c:a", "aac", *encode, "a.m3u8"],
                   cwd=short, check=True)
    for file in short.iterdir():
        if file.suffix != ".m3u8":
            add(f"/short/{file.name}", f"short/{file.name}", "video/mp2t")
    for kind in "va":
        lines = (short / f"{kind}.m3u8").read_text().split("\n")
        (root / f"{kind}.m3u8").write_text("\n".join(x if x.startswith("#") or not x else f"/short/{x}" for x in lines))
    episodes = []
    for number in range(1, 7):
        languages = ["eng", "vie"] if number % 2 else ["vie", "eng"]
        master = ["#EXTM3U"]
        for index, language in enumerate(languages):
            master.append(f'#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="a",NAME="{language}",LANGUAGE="{language}",URI="a{index}.m3u8"')
            master.append(f'#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID="s",NAME="{language}",LANGUAGE="{language}",URI="s-{language}.m3u8"')
            add(f"/api/hls/e{number}/a{index}.m3u8", "a.m3u8", media_backend_mock.HLS_TYPE)
            add(f"/api/hls/e{number}/s-{language}.m3u8", f"s{int(language == 'eng')}.m3u8", media_backend_mock.HLS_TYPE)
        master += ['#EXT-X-STREAM-INF:BANDWIDTH=1000000,RESOLUTION=320x180,AUDIO="a",SUBTITLES="s"', "v.m3u8"]
        (root / f"e{number}.m3u8").write_text("\n".join(master) + "\n")
        add(f"/api/hls/e{number}/master.m3u8", f"e{number}.m3u8", media_backend_mock.HLS_TYPE)
        add(f"/api/hls/e{number}/v.m3u8", "v.m3u8", media_backend_mock.HLS_TYPE)
        episodes.append({"season": 1 + number // 6, "episode": number % 6 or 1, "title": f"Part {number}",
                         "sources": [{"url": f"/api/hls/e{number}/master.m3u8"}]})
    series = {"slug": "s", "title": "Short", "mediaType": "tv", "epCount": 6}
    (root / "watch_s.json").write_text(json.dumps({"movie": series, "episodes": episodes}))
    for path in ("/api/watch/s", "/api/title/s"):
        add(path, "watch_s.json", "application/json")
    movie = {"slug": "m", "title": "Long", "mediaType": "movie"}
    (root / "watch.json").write_text(json.dumps({"movie": movie, "sources": [{"url": "/api/hls/m/master.m3u8"}]}))
    (root / "home.json").write_text(json.dumps({"top": [movie, {"slug": "many", "title": "Many", "mediaType": "movie"}, series,
                                                      *({"slug": name, "title": name, "mediaType": "movie"} for name in ("late", "never", "init"))]}))
    for path in ("/api/watch/m", "/api/title/m"):
        add(path, "watch.json", "application/json")
    add("/api/home", "home.json", "application/json")
    (root / "replica.json").write_text(json.dumps({"routes": routes}))


with tempfile.TemporaryDirectory() as folder:
    generate(pathlib.Path(folder))
    server = media_backend_mock.make_server("127.0.0.1", 0, quiet=True, replica=folder)
    requests = collections.Counter()
    reply = server.RequestHandlerClass.ranged_reply

    def count(handler, *args):
        requests[handler.path] += 1
        if "many" in sys.argv[1]:
            time.sleep(0.04)  # a round trip over Wi-Fi
        return reply(handler, *args)

    server.RequestHandlerClass.ranged_reply = count
    threading.Thread(target=server.serve_forever, daemon=True).start()
    code = subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}", folder], timeout=200).returncode
    unwanted = [path for path in requests if path.startswith(("/apng/t3/", "/apng/t4/"))]
    if "many" in sys.argv[1]:
        print(f"requests to the server: {sum(requests.values())}")
    if "playback_ui" in sys.argv[1] and requests["/no.webp"] != 6:  # once for each source that refuses, and once by the test
        print("FAIL: refused segments were asked for", requests["/no.webp"], "times")
        code = code or 1
    if unwanted:
        print("FAIL: fetched audio of other variants:", unwanted)
        code = code or 1
sys.exit(code)
