# Notices

NXFlix is licensed under the GNU GPL, version 3 (see `LICENSE`).
It is derived from **NXMP** by proconsule and darkxex,
<https://github.com/proconsule/nxmp>, commit
`c43b7fe93a85874e2453d9742ac4e8e5748cba4e`, GPL-3.0. Modified December 2026.

| File here | Origin | Changes |
|---|---|---|
| `src/platform/mpv_player.*` | NXMP `source/libmpv/` | Rewritten around events; options kept |
| `src/platform/renderer.*` | NXMP `source/backends/nxmp-render.*`, after averne's SwitchWave and Fizeau | Trimmed; dock resizing and a fixed set of textures added |
| `src/platform/main.cpp` | NXMP `source/main.cpp`, after SwitchWave | Startup sequence only |
| `src/platform/imgui_deko3d.*`, `shaders/` | NXMP, after ftpd by Michael Theall (MIT) and averne's Turnips | Unused font loader removed |
| `src/platform/imgui_nx.*` | Same (MIT) | Reduced to gamepad input |
| `src/platform/crash_report.*` | Akira `source/app/crash_report.cpp` and Arisa `src/provider/diagnostics/crash_reporter.cpp`, AGPL-3.0 (`licenses/Akira-AGPL-3.0.txt`) | Reduced to flushed breadcrumbs, terminate and CPU-register reports |

Bundled:

- Dear ImGui, MIT, commit `9ece0bdc` (`third_party/imgui/LICENSE.txt`)
- JSON for Modern C++ 3.12.0, MIT (`third_party/nlohmann/LICENSE.MIT`)
- DejaVu Sans 2.37 as `romfs/ui/fallback.ttf` (`licenses/DejaVu-LICENSE.txt`)
- Be Vietnam Pro Medium and Bold as `romfs/ui/medium.ttf` and `bold.ttf`
  (`licenses/BeVietnamPro-OFL.txt`)
- stb_image 2.34, public domain or MIT (`third_party/stb/stb_image.h`)
- Nunito Sans Bold as `romfs/mpv/subfont.ttf` (`licenses/NunitoSans-OFL.txt`), with
  letters added from Noto Sans (`licenses/NotoSans-OFL.txt`) and symbols from
  DejaVu Sans by `tools/make_subtitle_font.py`
- Mozilla CA root bundle via curl, MPL-2.0; the source and license notice are
  retained in `romfs/certs/ca-certificates.crt`

Linked into the `.nro`: mpv 0.36.0, FFmpeg 7.1 with averne's nvtegra patches
(configured as GPL v3), libuam, deko3d, libnx, libcurl, libjpeg-turbo, Mbed TLS, libass,
FreeType, HarfBuzz, FriBidi, dav1d, libplacebo, Lua and others from devkitPro.
If you give someone the `.nro`, the GPL requires you to offer them this source
too. Releases are built from the tagged source in this repository; the package
sources are named in `docker/Dockerfile`.
