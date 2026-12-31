# NXFlix

A small media player for a modded Nintendo Switch (Tegra X1, Atmosphère). It
browses a catalog on **your own** HTTP server and plays its HLS streams with
libmpv, deko3d and the nvtegra hardware decoder. The playback code comes from
[NXMP](https://github.com/proconsule/nxmp); see `NOTICE.md`. GPL-3.0.

NXFlix has no catalog or content of its own, and is not affiliated with Netflix
or Nintendo. Use it with media you have the right to play.

**Status:** it browses and plays on a real Switch. The self-update, and the fix
for a crash when starting again after an exit, have only run in desktop tests so
far. See [Check on hardware](#check-on-hardware).

- Home with a Top 10 and genre rows, Movies, Series, Genres, search
- H.264 and HEVC decoded in hardware; 1080p docked, 720p in the hand
- "Continue watching" and "My list" on Home; resumes a few seconds before where you stopped
- Plays the next episode by itself, and lists the episodes on top of the film
- Subtitles for a moment when you go back to catch a line
- Settings page, and audio, subtitle and quality menus during a film
- [Updates itself](#updates) from GitHub releases

## Install and configure

1. Copy `nxflix.nro` from the
   [latest release](https://github.com/LiusDev/nxflix/releases/latest) to
   `/switch/nxflix/` on the SD card.
2. Copy `config/config.example.json` to `/switch/nxflix/config.json`
   and edit it.
3. Start the app from the Homebrew Menu in **full-memory mode**: hold R while
   opening any game. The album applet has little memory for video.

| Key | Meaning |
|---|---|
| `serverBaseUrl` | Required. `http://` or `https://`, optional port and path |
| `serverApi` | `personal` (default) or `backend`; see [Server API](#server-api) |
| `apiKey` | Sent as `X-Api-Key` with every request; `""` for none |
| `preferredAudioLanguage`, `preferredSubtitleLanguage` | ISO 639 code such as `vie`; `""` for the stream's default |
| `maxHeightHandheld`, `maxHeightDocked` | Tallest HLS variant to choose (144–2160) |
| `autoUpdate` | `true` (default) or `false`; see [Updates](#updates) |

The app was once called Personal Player. If `/switch/nxflix/` has no
`config.json`, it copies the one in `/switch/personal-player/`.

If the file is missing or wrong, the app lists each problem and how to fix it.

## Updates

At each start the app asks GitHub for the latest release. If it is newer, the app
downloads it, checks its SHA-256, replaces its own `.nro`, starts again and shows
what is new. B puts the update off until the next start. A film is never
interrupted: the download waits until you stop it.

The previous version stays beside the app as `nxflix.nro.bak`. If a new one does
not start, delete `nxflix.nro` and rename the `.bak` file.

"Automatic updates" in the [settings](#settings), or `"autoUpdate": false` in
`config.json`, turns this off. GitHub is the only address
besides your own server, and hosts of pictures it names, that the app contacts.
Builds you make yourself have version 0.0.0 and never update.

## Build

You need Docker only (Intel or Apple Silicon/ARM):

```sh
./build.sh                      # writes nxflix.nro, version 0.0.0
./build.sh APP_VERSION=1.2.3    # as a release does
./build.sh clean
```

`docker/Dockerfile` pins the devkitPro image and checks the SHA-256 of the
FFmpeg, libmpv and libuam packages. With the same packages installed locally,
plain `make` works too.

### Release

1. Add a `## X.Y.Z` section to `CHANGELOG.md` and commit it.
2. `git tag vX.Y.Z && git push origin main vX.Y.Z`

`.github/workflows/release.yml` then runs the tests, builds `nxflix.nro` and
publishes it with that section as its notes. Installed copies update at their
next start.

## Controls

| | Catalog | Playback |
|---|---|---|
| A | Open / play | Pause |
| B | Back | Stop (or cancel opening) |
| ↑ ↓ | Move; ↑ from the top row reaches the tabs | ↓ lists the episodes of a series; ↑ hides the controls |
| X | More: details, My list, reload. On Play or an episode begun earlier: start over | Options: audio, subtitles, subtitle size, loudness, quality |
| Y | Search | Next episode, while the last one's end plays |
| ← → | Move; hold to go on | Seek 10 s; hold to go on |
| L R | Change tab, or season | Seek 60 s; hold to go on |
| − | Settings | |
| + | Exit | Exit |

On the console's own screen everything works by touch too. A tap opens or chooses,
a swipe scrolls, and a poster held for half a second shows what X shows. Play or an
episode begun earlier, held as long, starts over. The hints at the edges are buttons
as well, except Exit. During a film:

- a tap shows the controls or hides them; the buttons in the middle pause and move by 10 s
- two taps at the left or right go 10 s back or on, and each further one another 10 s
- a finger on the bar seeks, once it lifts
- a tap beside the options or the episodes closes them

With the `backend` API the catalog has four tabs: Home, Movies, Series and
Genres. Lists load further pages as you scroll, and Home adds shelves for the
eight largest genres. Y opens the system keyboard, and then shows every match. On
a server without `api/genres`, genres have no pictures or shelves.

The `personal` API has only Home
and search, and shows titles on plain tiles. The start animation stays until the
first screen has its pictures, for at most 6 s after the catalog arrives.

Holding a seek button moves the time shown, faster after 2.5 s; the film jumps
when you let go. The lighter part of the bar is already downloaded, and goes on
growing while paused. Playback starts, and restarts after a seek, with 6 s in
hand.

"Continue watching" and "My list" are the first rows on Home once they hold
something. A in the first plays at once; X offers the title's page, starting over
and removal, which keeps your place. "My list" holds 200 titles, added with X on a
poster or the button beside Play, and is kept in `/switch/nxflix/mylist.json`. The
rows show what is on the SD card, and the app asks the server for the first eight
titles of each again shortly after the start.

When an episode ends, the next one starts after 8 seconds; A starts it now and B
stops. After three without a button pressed, the app asks whether you are still
watching. Audio and subtitles picked by hand stay for the other episodes. If
subtitles are off and you go back up to 30 s, they show until the film is where it
was, if it has them in your language.

The app remembers where you stopped in the last 30 titles, for a series in up to
20 episodes each, in `/switch/nxflix/history.json`. Play then goes on 5 s earlier.
It saves when a title stops or pauses, when the app closes, and once a minute.
Less than 10 s of watching does not replace an earlier place. In the last 4 %,
at most 5 minutes, a title counts as finished: a film starts over next time and
a series goes on with the next episode.

Docking or undocking during a film changes over to the variant that fits
`maxHeightDocked` or `maxHeightHandheld`, at the same place, if there is one.
"Quality" in the options menu picks 1080p or 720p for the TV, also during a film,
and is kept in `settings.json`. In the hand 1080p is greyed out.

### Settings

Press − outside a film to set the audio language, whether films start with
subtitles and in which language, the subtitle size, how much louder films sound
in the hand (8 dB by default, with the peaks held back), the quality on the TV,
whether the next episode follows, subtitles after going back, and automatic
updates, or to look for an update now. The page saves when you leave it,
in `/switch/nxflix/settings.json`. Languages and `autoUpdate` come from
`config.json` until you choose something else here; a choice made here then wins.
Titles and descriptions follow the subtitle language, if the server has them in
several.

## Server API

The app speaks two APIs. `serverApi` in `config.json` selects one.

### `personal`

All replies are JSON. `type` is `movie` or `series`. `year`, `description` and
`durationSeconds` are optional.

```
GET api/home                          {"sections":[{"title","items":[{"id","type","title","year"}]}]}
GET api/search?q=TEXT                 {"items":[...]}
GET api/titles/ID                     {"id","type","title","year","description","durationSeconds",
                                       "seasons":[{"number","episodes":[{"id","number","title","durationSeconds"}]}]}
GET api/titles/ID/playback?episode=ID {"url","title","subtitles":[{"url","language","title"}]}
```

- Relative `url` values resolve against `serverBaseUrl`, not the API path.
- `url` must be an HLS playlist with MPEG-TS, MP4 or fMP4 segments.
- List subtitles in `subtitles` (WebVTT, SRT or ASS). FFmpeg ignores subtitle
  renditions inside an HLS playlist.
- Apart from pictures (see the `backend` API), everything must live on the
  configured scheme, host and port. The provider rejects other addresses. Desktop integration tests also exercise a process-
  wide connection allowlist; the Switch player uses native library networking.
- HTTPS is untested for the personal provider. FFmpeg does not verify
  certificates by default, so do not rely on it to protect `apiKey` on a
  hostile network.

### `backend`

```
GET api/home          {"top":[ITEM],"newSeries":[ITEM],"newMovies":[ITEM]}
                      optional: "hero":[ITEM], "genres":["NAME"], "showMeta":{SLUG:{"episodes":N}}
                      the live layout sends 10 top, 12 new series, 12 new movies, 5 hero
GET api/home?q=TEXT&genre=NAME&type=movie|tv&page=N    all optional
                      {"list":[ITEM],"more":true|false}
GET api/home/genre?genre=NAME    {"items":[ITEM]} (first 24)
GET api/genres        {"genres":[{"name","count","image"}],"locale"}
GET api/title/SLUG    {"movie":ITEM,"episodes":[EPISODE],"related":[ITEM]}
GET api/watch/SLUG    {"movie":ITEM,"sources":[{"url"}],"episodes":[EPISODE]}
ITEM                  {"slug","title","overview","mediaType":"movie"|"tv","year"}
                      optional: "poster","backdrop","genres","country","score","maxRes","viSubs","viDub"
                      TV summaries add "epCount","epTotal" and optional "nextAir"
EPISODE               {"season","episode","sources":[{"kind","url","label"}]}
                      optional: "title","overview","still","stills","runtime","score","airDate"
```

- Only `type=movie|tv` filters the list; `mediaType` is ignored by the API.
- `nextAir`, when present, is an optional `YYYY-MM-DD` string, including in
  `watch.movie`. `epTotal` is source metadata and may be less than, equal to, or
  greater than `epCount`; use the actual `episodes` list as the available count.

- `title` and `overview` are text, or an object keyed by language. The app shows
  `preferredSubtitleLanguage`, then English, then any other.
- `api/watch` is asked for once the focus has rested on Play, an episode or a
  title in "Continue watching" for 0.3 s, so a server that counts these requests counts more than were played.
- `poster` (2:3) and `backdrop` (16:9) are JPEG or PNG files, 480x720 and 960x540
  or so; larger ones only cost time. The address may be relative or a full
  `http://` or `https://` one, on any host; other hosts are not sent `apiKey`,
  and redirects are not followed. Three at a time are fetched, and none during playback.
- `poster`, `genres` and `country` may also be keyed by language.
- `runtime` is in minutes. The app plays the first entry in `sources` that works.
- Subtitles come from the master playlist's `SUBTITLES` renditions. Each must
  list exactly one file. It is fetched when the subtitle is chosen; one that
  cannot be loaded leaves a line in `log.txt`.
- Segments may be plain, or wrapped in a PNG file (`raWa` chunks, or after
  `IEND`). mpv reads the stream through a proxy on the console's loopback
  address, which unwraps segments and refuses any other server, segment URLs
  included.
- A server may answer 200 with a picture in place of a segment, when it does not
  allow the title to be played: a WebP file, or a PNG without a segment. The app
  then goes on to the next entry in `sources`, each at most once, and says so when
  none is left. It does not ask for that segment again.
- A request gives up after 8 s without a connection or 10 s of silence. API calls
  and playlists are tried up to three times when the connection fails or the
  server answers 500, 502, 503 or 504. Home then tries again every 10 s, and a
  picture after 20 s. Failures are listed in `log.txt`.
- The proxy passes each segment on as it arrives, retries a broken transfer
  twice, and gives up on a server that is silent for 10 s. Avoid byte-range
  playlists: every range downloads the full file again.
- Of a master playlist, mpv sees one variant and that variant's audio group. If
  variants differ only in their audio, the app takes the first one with
  `preferredAudioLanguage`. FFmpeg would otherwise download the same video once
  per variant.
- With more than 8 audio tracks, mpv sees only the chosen one, since FFmpeg opens
  them all before the first picture. Choosing another reopens the stream at the
  same place, which takes a few seconds; with 8 or fewer the change is immediate.
- The proxy repackages fMP4 as MPEG-TS without re-encoding, because FFmpeg's HLS
  reader stalls when it seeks out of an unfinished fMP4 segment. This covers
  H.264, HEVC, AAC, AC-3 and E-AC-3. Other codecs, encrypted streams and byte
  ranges pass through unchanged, and may stall when you seek.
- Seeking is exact, so it downloads and decodes from the last key frame. Segments
  of 4 to 6 seconds, each starting with a key frame, seek faster than long ones.
- `sources` are alternatives. If the first one's playlists cannot be read, the
  app tries the next.
- The app fetches the playlists, the init segment and the first audio segments
  in parallel before it opens a title, and reuses connections, so the server
  should support HTTP/1.1 keep-alive. A server that sends headers and body in
  separate packets should set `TCP_NODELAY`; without it, each reply can wait for
  the client's delayed ACK. In Python's `http.server`, set
  `disable_nagle_algorithm = True` on the handler class.

## Mock servers

### Personal API mock

```sh
./tools/make_test_media.sh                       # optional; needs FFmpeg with x264 and x265
python3 tools/mock_server.py --host 0.0.0.0      # port 8080; --api-key KEY to require a key
```

Set `serverBaseUrl` to `http://<your PC's address>:8080`. The catalog works
without generated media; only playback needs it.

### Backend API mock

`tools/media_backend_mock.py` serves the `backend` API. To use it from a Switch,
start it with `--host 0.0.0.0` and set `serverApi` to `backend` and
`serverBaseUrl` to `http://<your PC's address>:8091`. `127.0.0.1` would mean the
Switch itself.

It provides home/title/watch/search responses, multi-rendition HLS, audio and
subtitle renditions, byte ranges, synthetic HEVC/H.264 media, and both APNG
`raWa` and post-`IEND` wrappers. It makes no external requests and serves only
locally generated synthetic media with neutral sample titles.

```sh
./tools/make_test_media.sh
python3 tools/media_backend_mock.py --host 127.0.0.1 --port 8091
```

Use `--host 0.0.0.0` for LAN access. Its HTTP contract tests are in
`tests/test_media_backend_mock.py`; media-specific checks skip when fixtures
are absent.

A recorded replica keeps the same protocol but uses local captured responses
and media instead of the synthetic catalog:

```sh
python3 tools/media_backend_mock.py --host 0.0.0.0 --port 8091 \
  --replica /absolute/path/to/backend-replica
```

The directory's `replica.json` maps request paths to local files and names a
timing profile for each response class. Playlist origins are rewritten to the
mock, while recorded API documents, opaque segment paths, APNG wrappers, byte
ranges and semantic HTTP headers are preserved. `ttfbSeconds` delays the
response headers and `bytesPerSecond` limits the response body. Raw timing
samples can be kept beside the manifest for comparison. The server never
forwards requests upstream.

A replica can also contain a generated catalog with complete fictional
metadata, local poster/backdrop artwork, movies and multi-episode series:

```sh
python3 tools/expand_replica_catalog.py --replica /absolute/path/to/backend-replica --count 120
# Optional: extract JPEG artwork from a local video instead of generated PNGs.
python3 tools/expand_replica_catalog.py --replica /absolute/path/to/backend-replica --video /path/to/video.mp4
```

The generator adds `catalog.json` and reuses the existing HLS media rather than
copying it for every title. The video is not encrypted: every segment is a PNG
file carrying the original bytes, which the player cuts out. Three forms are
generated:

- `/apng/<token>`: video in a `raWa` chunk. Used by nearly every title.
- `/tt/<token>`, playable: video after the PNG's `IEND`. Used by
  `local-story-034` and `local-story-067`.
- `/tt/<token>`, refused: a 72-byte `image/webp` without video, as answered when
  playback is not authorized. Used by `local-story-100` to test error handling.

Live sports are outside this catalog replica; they use external MPEG-DASH with
ClearKey channels.

With a catalog present, home/search support
arbitrary `q` text, `page` (24 items per page), `genre`, `country` and `type`;
`mediaType` is not a filter, matching the recorded API. Title/watch routes work
for every generated slug. Series use the same summary, episode and related-item
projections as the API, including episode stills and per-episode sources.
Search ignores case and Vietnamese accents. Images are local PNG or JPEG files,
and all catalog names, descriptions, identifiers and URLs are neutral fixtures.
Replicas without
`catalog.json` retain their original static-route behavior.

By default artwork URLs are relative to the API server. To mirror a backend
whose artwork is served from a separate static origin, give a second local
origin; the mock then starts both HTTP listeners and writes absolute artwork
URLs to the catalog responses:

```sh
python3 tools/media_backend_mock.py --host 0.0.0.0 --port 8091 \
  --replica /absolute/path/to/backend-replica \
  --asset-base-url http://192.168.1.20:8092
```

The API, playlists and media remain on port 8091; only `/assets/...` responses
use the second origin. No external network request is made.

TLS/CDN behavior and Wi-Fi conditions cannot be made byte-for-byte identical
to another network. A useful replica therefore records repeated measurements
and replays their median timing rather than claiming a universal constant.

## Tests

```sh
make -C tests -j4 check   # parsers, sessions, mock servers and real HTTP
./tests/playback.sh       # Docker: player and UI against both mocks
```

`playback.sh` also opens and seeks backend titles over a simulated slow link,
and fails if a file is fetched twice or connections are not reused. It also
generates a stream with 20-second segments and several audio codecs, compares
the repackaged media with the original frame by frame, and seeks in it. For timings
worth comparing, run `make -C tests bench` alone in that container.

`check` needs a C++17 compiler, libcurl and Python 3. `playback.sh` runs the
same player and UI code as the Switch, but on Debian's mpv and FFmpeg, with
software decoding and no screen or sound. The desktop tests exercise the
network guard directly; they do not exercise Switch `nvtegra`, deko3d or `hos`
audio output.

GitHub runs `check` and `playback.sh` on every push to `main` and on pull requests.

`make -C tests shots SERVER=http://ADDRESS:8091 SHOTS=DIRECTORY`, in the same
container, drives the real UI on a running `backend` server and saves pictures
of every screen as PPM files.

## Check on hardware

Warnings from the last run, including mpv's, are in
`/switch/nxflix/log.txt`, and those of the run before in `log.prev.txt`. The log
ends with the memory left locked at exit, which should be `0 locked blocks`:
libnx has no `pthread_detach()`, so `src/platform/thread_detach.cpp` supplies it.
Without it, the stacks of mpv's detached threads stay locked in the Homebrew
Menu's process, and the next app started there can crash.

- [ ] The system keyboard (Y) opens and closes, and the results appear
- [ ] Start animation, posters and backdrops; scroll fast through all tabs
- [ ] Posters still right after playing a title, and after docking and undocking
- [ ] Starts, shows text, and exits cleanly to the Homebrew Menu. An exit that takes
      over 4 s ends the process; `trace.txt` then names the last step finished
- [ ] Overlay says `nvtegra` for H.264 and HEVC, at 720p and 1080p
- [ ] Exit with + and start again, several times, with and without playing a title
- [ ] A title with dozens of audio tracks and subtitles
- [ ] Audio plays and stays in sync
- [ ] Vietnamese subtitles render in Nunito Sans
- [ ] "Louder" in the hand: speech is louder, and loud scenes do not crackle
- [ ] A title the server refuses shows an error, and the next title plays
- [ ] Update from one release to the next: restart, notes, `nxflix.nro.bak`
- [ ] An episode runs into the next, and the screen stays on between them
- [ ] ↓ during an episode: pictures appear, and the film goes on without a stutter
- [ ] Seek, track menu, stop, and starting another title
- [ ] Dock and undock while playing and while paused: the overlay shows the new height
- [ ] Sleep and wake; HOME → Close; Wi-Fi loss during playback
- [ ] HTTPS, if you use it
- [ ] `backend` API: opens, seeks, and still plays after sleep and wake

## Limits

Chinese, Japanese and Korean text does not render in the UI or in subtitles.

## Layout

```
src/core/       DTOs, both providers, config, HLS parsing, session and updates
src/platform/   mpv player, stream proxy, network guard and HTTP client;
                UI logic (app), its look (app_view, ui_draw), picture cache;
                renderer, input and main (Switch)
tools/          development-only mock servers and synthetic media
```
