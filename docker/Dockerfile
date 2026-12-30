# Build environment for nxflix.nro (linux/amd64 and linux/arm64).
#
# FFmpeg (nvtegra), libmpv (deko3d) and libuam are not in the devkitPro
# repositories. They come from the package set that wiliwili builds and ships;
# its PKGBUILDs are at https://github.com/xfangfang/wiliwili/tree/yoga/scripts/switch
FROM devkitpro/devkita64:20251117

ARG PKG_BASE=https://github.com/xfangfang/wiliwili/releases/download/v0.1.0
RUN set -eu; mkdir /tmp/pkgs; cd /tmp/pkgs; \
    curl -fsSL --parallel --remote-name-all \
        "$PKG_BASE/libuam-f8c9eef01ffe06334d530393d636d69e2b52744b-1-any.pkg.tar.zst" \
        "$PKG_BASE/switch-ffmpeg-7.1-1-any.pkg.tar.zst" \
        "$PKG_BASE/switch-libmpv_deko3d-0.36.0-2-any.pkg.tar.zst"; \
    { echo "1f1b68db3364b3fd8c44a6f1504f03136fe163a2e1319ae8b947e2a7b74f1204  libuam-f8c9eef01ffe06334d530393d636d69e2b52744b-1-any.pkg.tar.zst"; \
      echo "993e8ce950cf43040f1c213daf66c6dd4cd7e89d731ea6239856a76b40d65fa6  switch-ffmpeg-7.1-1-any.pkg.tar.zst"; \
      echo "bcdf176062d0826dd568bbd4d84571e9cb48ba00865dcd9f9b10b55d9847f2be  switch-libmpv_deko3d-0.36.0-2-any.pkg.tar.zst"; \
    } | sha256sum -c -; \
    dkp-pacman -U --noconfirm ./*.pkg.tar.zst; \
    rm -rf /tmp/pkgs

WORKDIR /src
