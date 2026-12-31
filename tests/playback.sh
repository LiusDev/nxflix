#!/bin/sh
# Playback and UI tests in Docker, with desktop libmpv and generated media.
set -eu
cd "$(dirname "$0")/.."
docker build -q -t nxflix-test -f docker/player-test.Dockerfile docker >/dev/null
exec docker run --rm --user "$(id -u):$(id -g)" -v "$PWD":/src nxflix-test sh -c '
    [ -f tools/media/subs/eng.vtt ] || sh tools/make_test_media.sh
    make -s -C tests -j4 ../build/Linux/test_player ../build/Linux/test_ui ../build/Linux/test_backend_player \
        ../build/Linux/test_backend_ui ../build/Linux/test_long_segments ../build/Linux/test_many_tracks ../build/Linux/test_playback_ui ../build/Linux/test_series_ui ../build/Linux/test_touch_ui ../build/Linux/bench_backend
    make -s -C tests -j8 -k playback'
