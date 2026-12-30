#!/bin/sh
# Builds nxflix.nro in Docker. Arguments go to make, e.g. ./build.sh clean
set -eu
cd "$(dirname "$0")"
docker build -q -t nxflix-build docker >/dev/null
exec docker run --rm --user "$(id -u):$(id -g)" -v "$PWD":/src nxflix-build make -j4 "$@"
