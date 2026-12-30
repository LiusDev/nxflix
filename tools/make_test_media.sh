#!/bin/sh
# Generates 20 s of synthetic HLS media in tools/media/ (about 10 MB).
#   ts/    H.264, 720p + 1080p, MPEG-TS, two audio languages
#   fmp4/  HEVC, 720p, fragmented MP4
#   subs/  WebVTT
set -eu
command -v ffmpeg >/dev/null || { echo "ffmpeg not found. Only playback needs it; tests run without it." >&2; exit 1; }
cd "$(dirname "$0")"
mkdir -p media/ts media/fmp4 media/subs
quiet="-hide_banner -loglevel error -y"

# shellcheck disable=SC2086
ffmpeg $quiet -f lavfi -i "testsrc2=size=1920x1080:rate=30:duration=20" \
  -f lavfi -i "sine=frequency=440:duration=20" -f lavfi -i "sine=frequency=880:duration=20" \
  -filter_complex "[0:v]split[a][b];[b]scale=1280:720[c]" \
  -map "[c]" -map "[a]" -map 1:a -map 2:a \
  -c:v libx264 -preset ultrafast -pix_fmt yuv420p -g 60 -sc_threshold 0 \
  -b:v:0 1200k -maxrate:v:0 1500k -bufsize:v:0 1500k -b:v:1 3000k -maxrate:v:1 3500k -bufsize:v:1 3500k \
  -c:a aac -ac 2 -b:a 96k \
  -f hls -hls_time 4 -hls_playlist_type vod -hls_segment_type mpegts \
  -hls_segment_filename "media/ts/%v_%03d.ts" -master_pl_name master.m3u8 \
  -var_stream_map "v:0,agroup:aud,name:v720 v:1,agroup:aud,name:v1080 a:0,agroup:aud,language:vie,name:audio_vie,default:yes a:1,agroup:aud,language:eng,name:audio_eng" \
  "media/ts/%v.m3u8" &
first=$!

# shellcheck disable=SC2086
ffmpeg $quiet -f lavfi -i "testsrc2=size=1280x720:rate=30:duration=20" \
  -f lavfi -i "sine=frequency=660:duration=20" \
  -map 0:v -map 1:a -c:v libx265 -preset ultrafast -x265-params log-level=error:keyint=60 \
  -tag:v hvc1 -pix_fmt yuv420p -b:v 1200k -c:a aac -ac 2 -b:a 96k \
  -f hls -hls_time 4 -hls_playlist_type vod -hls_segment_type fmp4 \
  -hls_fmp4_init_filename "v720_init.mp4" -hls_segment_filename "media/fmp4/%v_%03d.m4s" \
  -master_pl_name master.m3u8 -var_stream_map "v:0,a:0,name:v720" "media/fmp4/%v.m3u8"
wait "$first"

cat > media/subs/vie.vtt <<'VTT'
WEBVTT

00:00:01.000 --> 00:00:08.000
Đêm nay trời đầy sao trên bến cảng.

00:00:09.000 --> 00:00:19.000
Phụ đề tiếng Việt: ă â đ ê ô ơ ư ế ộ ữ ỹ
VTT
cat > media/subs/eng.vtt <<'VTT'
WEBVTT

00:00:01.000 --> 00:00:08.000
The harbor is full of stars tonight.

00:00:09.000 --> 00:00:19.000
English subtitles.
VTT
echo "Wrote $(pwd)/media"
