#!/usr/bin/env python3
"""Expand a local replica with fictional metadata and generated artwork.

The HLS/APNG media and timing profiles are reused unchanged. No network access
or third-party Python packages are required.
"""
import argparse
import copy
import datetime
import hashlib
import json
import pathlib
import re
import struct
import subprocess
import zlib

from media_backend_mock import RecordedReplica


GENRES_EN = [
    "Action & Adventure", "Television", "Kids", "Mystery", "War", "Drama",
    "Family", "Fantasy", "Thriller", "Animation", "Comedy", "Action",
    "Crime", "Science Fiction", "Horror", "Romance", "History", "Western",
    "Music", "Adventure", "Documentary", "Reality", "Sci-Fi & Fantasy",
    "Soap", "Talk", "War & Politics",
]
COUNTRIES = [
    ({"vi": "Việt Nam", "en": "Vietnam"}, "VN", "viet-nam"),
    ({"vi": "Hoa Kỳ", "en": "United States"}, "US", "united-states"),
    ({"vi": "Anh", "en": "United Kingdom"}, "GB", "united-kingdom"),
    ({"vi": "Hàn Quốc", "en": "South Korea"}, "KR", "south-korea"),
    ({"vi": "Nhật Bản", "en": "Japan"}, "JP", "japan"),
    ({"vi": "Pháp", "en": "France"}, "FR", "france"),
    ({"vi": "Canada", "en": "Canada"}, "CA", "canada"),
    ({"vi": "Úc", "en": "Australia"}, "AU", "australia"),
    ({"vi": "Tây Ban Nha", "en": "Spain"}, "ES", "spain"),
    ({"vi": "Đức", "en": "Germany"}, "DE", "germany"),
    ({"vi": "Thái Lan", "en": "Thailand"}, "TH", "thailand"),
    ({"vi": "Singapore", "en": "Singapore"}, "SG", "singapore"),
]
TITLE_STEMS = [
    ("Chân Trừu Lặng", "Silent Horizon"),
    ("Tín Hiệu Cuối", "Final Signal"),
    ("Vùng Đêm Xanh", "Azure Night"),
    ("Hành Trình Ngược", "Reverse Journey"),
    ("Mật Mã Bóng Tối", "Shadow Cipher"),
    ("Bờ Biển Quên", "Forgotten Coast"),
    ("Thành Phố Vô Cực", "Endless City"),
    ("Dấu Vết Băng Giá", "Frozen Trace"),
    ("Bản Giao Hưởng Lửa", "Fire Symphony"),
    ("Hành Tinh Ẩn", "Hidden Planet"),
    ("Cánh Cửa Thứ Bảy", "Seventh Door"),
    ("Ký Ức Điện Tử", "Electric Memory"),
    ("Săn Đuổi", "The Chase"),
    ("Vệ Tinh Đỏ", "Red Satellite"),
    ("Trung Tâm Bão", "Storm Center"),
    ("Khu Vườn Máy", "Machine Garden"),
]
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
# A 1x1 WebP answered instead of a video segment when playback is refused. Only
# its 72-byte size and image/webp MIME matter.
PLACEHOLDER_WEBP = bytes.fromhex(
    "524946464000000057454250565038580a00000010000000000000000000"
    "414c504802000000000056503820180000003001009d012a010001000140"
    "2625a400037000fefd366800")
STREAM_PLAYLISTS = {
    "v720": "v720.m3u8", "v": "v1080.m3u8",
    "a0": "a0.m3u8", "a1": "a1.m3u8", "a2": "a2.m3u8", "a3": "a3.m3u8",
}


def opaque_token(label):
    result = ""
    counter = 0
    while len(result) < 342:
        result += hashlib.sha256(f"local-replica:{label}:{counter}".encode()).hexdigest()
        counter += 1
    return result[:342]


def chunk(kind, payload):
    return (struct.pack(">I", len(payload)) + kind + payload +
            struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))


def write_picture(path, width, height, seed):
    """Write deterministic, distinct gradient artwork without dependencies."""
    rows = bytearray()
    bands = 12
    for y in range(height):
        row = bytearray((0,))
        for band in range(bands):
            phase = (seed * 29 + band * 47 + y * 3 // height) % 256
            diagonal = ((band * width // bands + y * (1 + seed % 3)) // 90 + seed) % 7
            red = (18 + phase + diagonal * 13 + y * 55 // height) % 220
            green = (22 + seed * 17 + band * 11 + y * 31 // height) % 190
            blue = (38 + seed * 23 + (bands - band) * 13 + diagonal * 17) % 235
            if (band + seed) % 5 == 0:
                red, green, blue = red // 3, green // 3, blue // 3
            if (y + seed * 13) % (height // 4) < height // 45:
                red, green, blue = min(255, red + 65), min(255, green + 35), min(255, blue + 25)
            start = band * width // bands
            end = (band + 1) * width // bands
            row.extend(bytes((red, green, blue)) * (end - start))
        rows.extend(row)
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(PNG_SIGNATURE + chunk(b"IHDR", header) +
                     chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def video_duration(video):
    result = subprocess.check_output([
        "ffprobe", "-v", "error", "-show_entries", "format=duration",
        "-of", "default=noprint_wrappers=1:nokey=1", str(video),
    ], text=True)
    return float(result.strip())


def write_video_pictures(video, second, poster, backdrop):
    poster.parent.mkdir(parents=True, exist_ok=True)
    backdrop.parent.mkdir(parents=True, exist_ok=True)
    # Remove the common cinematic letterbox before cropping artwork.
    filters = (
        "[0:v]crop=iw:trunc(ih*0.76/2)*2:0:trunc(ih*0.12/2)*2,split=2[wide][tall];"
        "[wide]scale=960:540:force_original_aspect_ratio=increase,crop=960:540[backdrop];"
        "[tall]scale=480:720:force_original_aspect_ratio=increase,crop=480:720[poster]"
    )
    subprocess.run([
        "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
        "-ss", f"{second:.3f}", "-i", str(video),
        "-filter_complex", filters,
        "-map", "[backdrop]", "-frames:v", "1", "-q:v", "3", str(backdrop),
        "-map", "[poster]", "-frames:v", "1", "-q:v", "3", str(poster),
    ], check=True)


def timestamp(index, updated=False):
    value = datetime.datetime(2018, 1, 1, tzinfo=datetime.timezone.utc)
    value += datetime.timedelta(days=index * 19 + (37 if updated else 0))
    return value.isoformat().replace("+00:00", "Z")


def make_episodes(index, count):
    if index % 3:
        return []
    episodes = []
    episode_number = 0
    release = datetime.date(2024 + index % 3, 1 + index % 9, 1)
    for season in range(1, 2 + index % 2):
        for number in range(1, 7 + index % 3):
            episode_number += 1
            stills = []
            for step in range(6):
                backdrop = ((index * 7 + episode_number * 3 + step * 11) % count) + 1
                stills.append(f"/assets/backdrops/local-story-{backdrop:03d}.jpg")
            episodes.append({
                "season": season,
                "episode": number,
                "title": f"Tập {number}: Chuyển động {index:03d}",
                "overview": (
                    f"Tập {number} của mùa {season}: một tình huống mới buộc các nhân vật "
                    "phải thay đổi kế hoạch."
                ),
                "still": stills[0],
                "stills": stills,
                "runtime": 34 + (index + season + number) % 25,
                "score": round(6.4 + ((index + number + season) * 17 % 31) / 10, 1),
                "airDate": (release + datetime.timedelta(days=episode_number * 7)).isoformat(),
                "sources": [],
            })
    return episodes


def expand(root, count, video=None):
    manifest_path = root / "replica.json"
    manifest = json.loads(manifest_path.read_text())
    home_template = json.loads((root / "api/home.json").read_text())
    title_template = json.loads((root / "api/title.json").read_text())
    watch_template = json.loads((root / "api/watch.json").read_text())
    existing_catalog = root / "catalog.json"
    if existing_catalog.is_file():
        movie_template = copy.deepcopy(json.loads(existing_catalog.read_text())["items"][0]["movie"])
    else:
        movie_template = copy.deepcopy(watch_template["movie"])
    for transient in ("epCount", "epTotal", "nextAir"):
        movie_template.pop(transient, None)
    genres_vi = home_template["genres"]
    if len(genres_vi) != len(GENRES_EN):
        raise ValueError("genre template has an unexpected size")

    home = {key: copy.deepcopy(value) for key, value in home_template.items()
            if key not in {"list", "top", "newSeries", "newMovies", "hero", "heroPreview",
                           "more", "page", "total"}}
    title = {key: copy.deepcopy(value) for key, value in title_template.items()
             if key not in {"movie", "episodes", "related"}}
    title.update({
        "languages": {"audio": ["vie", "eng"], "subtitles": ["vie", "eng"]},
        "catalog": "local",
        "watch": {"seconds": 0, "views": 0, "plays": 0, "completed": 0, "rate": None},
    })
    watch = {key: copy.deepcopy(value) for key, value in watch_template.items()
             if key not in {"movie", "episodes", "sources"}}
    media_url = movie_template["hlsUrl"]
    items = []
    duration = video_duration(video) if video else 0
    reuse_artwork = (not video and
                     (root / "assets" / "posters" / "local-story-001.jpg").is_file() and
                     (root / "assets" / "backdrops" / "local-story-001.jpg").is_file())
    extension = "jpg" if video or reuse_artwork else "png"
    image_type = "image/jpeg" if video or reuse_artwork else "image/png"
    for route in list(manifest["routes"]):
        if route.startswith(("/assets/posters/", "/assets/backdrops/", "/tt/", "/api/hls/local-story-")):
            del manifest["routes"][route]
    image_headers = {
        "Access-Control-Allow-Origin": "*",
        "Cache-Control": "public, max-age=604800, immutable, no-transform",
    }
    api_hls_headers = copy.deepcopy(
        manifest["routes"]["/api/hls/sample-movie/master.m3u8"].get("headers", {}))

    # Most streams use /apng/<token>, with the video in a PNG raWa chunk. A few
    # series use /tt/<token>: "wrapped" ones carry the video after the PNG's
    # IEND, "placeholder" ones answer a tiny WebP as when playback is refused.
    placeholder_path = root / "media" / "placeholder.webp"
    placeholder_path.parent.mkdir(parents=True, exist_ok=True)
    placeholder_path.write_bytes(PLACEHOLDER_WEBP)
    tt_headers = {
        "Access-Control-Allow-Origin": "*",
        "Access-Control-Allow-Headers": "*",
        "Access-Control-Allow-Methods": "GET, HEAD, OPTIONS",
        "Access-Control-Max-Age": "86400",
        "Cache-Control": "public, max-age=604800, s-maxage=604800, immutable, no-transform",
        "x-content-type-options": "nosniff",
    }
    for variant in ("wrapped", "placeholder"):
        (root / "playlists" / variant).mkdir(parents=True, exist_ok=True)
        for filename in STREAM_PLAYLISTS.values():
            def replace_segment(match):
                source = manifest["routes"][match.group(0)]
                new = "/tt/" + opaque_token(f"tt:{variant}:{match.group(0)}")
                if variant == "wrapped":
                    route = {**source, "contentType": "image/png", "wrap": "iend"}
                else:
                    route = {"file": "media/placeholder.webp", "contentType": "image/webp",
                             "profile": "video"}
                manifest["routes"][new] = {**route, "headers": tt_headers}
                return new
            rendered = re.sub(r"/apng/[0-9a-f]+", replace_segment,
                              (root / "playlists" / filename).read_text())
            if "#EXT-X-MAP:" not in rendered or "/tt/" not in rendered:
                raise ValueError("playlist has no segment URIs: " + filename)
            (root / "playlists" / variant / filename).write_text(rendered)

    for offset in range(count):
        number = offset + 1
        slug = f"local-story-{number:03d}"
        tt_variant = {33: "wrapped", 66: "wrapped", 99: "placeholder"}.get(offset)
        vi_stem, en_stem = TITLE_STEMS[offset % len(TITLE_STEMS)]
        country, country_code, country_slug = COUNTRIES[offset % len(COUNTRIES)]
        # Two deliberately large categories exercise filtered pagination;
        # the remaining titles still cover every captured genre.
        primary = (0 if offset < 30 else 1 if offset < 60
                   else (offset - 60) % len(genres_vi))
        secondary = (offset * 7 + 3) % len(genres_vi)
        genre_indexes = list(dict.fromkeys((primary, secondary)))
        vi_genres = [genres_vi[index] for index in genre_indexes]
        en_genres = [GENRES_EN[index] for index in genre_indexes]
        poster = f"/assets/posters/{slug}.{extension}"
        backdrop = f"/assets/backdrops/{slug}.{extension}"
        movie = copy.deepcopy(movie_template)
        episodes = make_episodes(offset, count)
        movie.update({
            "_id": f"{number:024x}",
            "slug": slug,
            "backdrop": backdrop,
            "country": copy.deepcopy(country),
            "countryCode": country_code,
            "countrySlug": country_slug,
            "createdAt": timestamp(offset),
            "genres": {"en": en_genres, "vi": vi_genres},
            "hlsUrl": (f"/api/hls/{slug}/master.m3u8" if tt_variant else media_url),
            "maxHeight": 1080,
            "maxRes": "1080p",
            "mediaType": "tv" if episodes else "movie",
            "okruId": "",
            "overview": {
                "vi": (f"{vi_stem} {number:03d} là một câu chuyện hư cấu thuộc thể loại "
                       f"{vi_genres[0]}. Nhân vật chính phải lựa chọn giữa an toàn và sự thật "
                       "trong một hành trình nhiều biến đổi."),
                "en": (f"{en_stem} {number:03d} is a fictional {en_genres[0].lower()} story. "
                       "Its protagonist must choose between safety and the truth during "
                       "an unpredictable journey."),
            },
            "poster": {"en": poster, "vi": poster},
            "score": round(4.5 + (offset * 37 % 51) / 10, 1),
            "search": f"{slug} {vi_stem} {en_stem} {' '.join(vi_genres + en_genres)}",
            "title": {"vi": f"{vi_stem} {number:03d}", "en": f"{en_stem} {number:03d}"},
            "tmdbId": 9000000 + number,
            "tokens": [slug, f"story-{number:03d}", f"title-{number:03d}"],
            "updatedAt": timestamp(offset, True),
            "viDub": offset % 4 == 0,
            "viSubs": True,
            "votes": 25 + offset * 173,
            "year": 1985 + offset % 42,
            "views": 1000 + offset * 7919,
        })
        if tt_variant:
            master_lines = []
            for line in (root / "playlists" / "master.m3u8").read_text().splitlines():
                line = re.sub(
                    r"/api/hls/sample-movie/(v720|v|a0|a1|a2|a3)\.m3u8",
                    lambda match: f"/api/hls/{slug}/{match.group(1)}.m3u8", line)
                master_lines.append(line)
            master_file = f"playlists/{tt_variant}/{slug}-master.m3u8"
            (root / master_file).write_text("\n".join(master_lines) + "\n")
            manifest["routes"][f"/api/hls/{slug}/master.m3u8"] = {
                "file": master_file, "contentType": "application/vnd.apple.mpegurl",
                "headers": api_hls_headers, "profile": "master",
            }
            for kind, filename in STREAM_PLAYLISTS.items():
                manifest["routes"][f"/api/hls/{slug}/{kind}.m3u8"] = {
                    "file": f"playlists/{tt_variant}/{filename}",
                    "contentType": "application/vnd.apple.mpegurl",
                    "headers": api_hls_headers,
                    "profile": "videoPlaylist" if kind.startswith("v") else "audioPlaylist",
                }
        if episodes:
            movie["epCount"] = len(episodes)
            if offset % 9 == 0:
                movie["epTotal"] = len(episodes) + 2
            elif offset % 11 == 0:
                movie["epTotal"] = max(1, len(episodes) - 2)
            else:
                movie["epTotal"] = len(episodes)
            if offset % 7 == 0 or offset % 9 == 0:
                movie["nextAir"] = (datetime.date(2027, 1 + offset % 12, 10)).isoformat()
        items.append({"movie": movie, "episodes": episodes})
        poster_path = root / poster.lstrip("/")
        backdrop_path = root / backdrop.lstrip("/")
        if video:
            second = duration * (offset + 1) / (count + 1)
            write_video_pictures(video, second, poster_path, backdrop_path)
        elif not reuse_artwork:
            write_picture(poster_path, 480, 720, number)
            write_picture(backdrop_path, 960, 540, number + 1000)
        manifest["routes"][poster] = {
            "file": poster.lstrip("/"), "contentType": image_type,
            "headers": image_headers,
        }
        manifest["routes"][backdrop] = {
            "file": backdrop.lstrip("/"), "contentType": image_type,
            "headers": image_headers,
        }

    catalog = {"version": 1, "pageSize": 24, "home": home,
               "title": title, "watch": watch, "items": items}
    (root / "catalog.json").write_text(json.dumps(catalog, ensure_ascii=False, indent=2))
    manifest["catalog"] = "catalog.json"
    manifest["titleSlug"] = items[0]["movie"]["slug"]
    manifest_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2))

    # Keep representative documents useful for direct inspection. The running
    # server generates every slug, filter and page from catalog.json instead.
    replica = RecordedReplica(root)
    home_document = replica.home_document()
    home_document.update({
        "list": [copy.deepcopy(entry["movie"]) for entry in items[:24]],
        "more": len(items) > 24, "page": 1, "total": len(items),
    })
    (root / "api/home.json").write_text(json.dumps(home_document, ensure_ascii=False, indent=2))
    (root / "api/search.json").write_text(json.dumps(home_document, ensure_ascii=False, indent=2))
    (root / "api/title.json").write_text(json.dumps(replica.title_document(items[0]), ensure_ascii=False, indent=2))
    (root / "api/watch.json").write_text(json.dumps(replica.watch_document(items[0]), ensure_ascii=False, indent=2))
    return items


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--replica", required=True, help="directory containing replica.json")
    parser.add_argument("--count", type=int, default=120)
    parser.add_argument("--video", help="optional local video used to extract poster/backdrop frames")
    args = parser.parse_args()
    if args.count < 24:
        parser.error("--count must be at least 24")
    root = pathlib.Path(args.replica).resolve()
    items = expand(root, args.count, pathlib.Path(args.video).resolve() if args.video else None)
    episodes = sum(len(entry["episodes"]) for entry in items)
    print(f"Generated {len(items)} titles, {episodes} episodes and {len(items) * 2} local images")


if __name__ == "__main__":
    main()
