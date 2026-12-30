# Linux environment with desktop libmpv and FFmpeg. Runs tests/test_player.cpp
# and tools/make_test_media.sh. It cannot exercise nvtegra, deko3d or audio out.
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
        g++ make python3 ffmpeg libmpv-dev libcurl4-openssl-dev ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
