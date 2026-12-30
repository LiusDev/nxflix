#include "../src/core/hls.hpp"

#include "../src/core/catalog.hpp"
#include "check.hpp"

using namespace pp;

int main() {
    // A master playlist, with Windows line ends and commas inside quotes
    const std::string text =
        "#EXTM3U\r\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",NAME=\"English, stereo\",LANGUAGE=\"eng\",DEFAULT=YES,URI=\"en.m3u8\"\r\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",NAME=\"Tiếng Việt\",LANGUAGE=\"vie\",DEFAULT=NO,URI=\"vi.m3u8?a=1,2\"\r\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"ac3\",LANGUAGE=\"eng\",URI=\"en-ac3.m3u8\"\r\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",NAME=\"In the video\"\r\n"
        "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"s\",NAME=\"Việt\",LANGUAGE=\"vie\",URI=\"s.m3u8\"\r\n"
        "#EXT-X-I-FRAME-STREAM-INF:BANDWIDTH=1,URI=\"frames.m3u8\"\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=9,CODECS=\"avc1,mp4a\",RESOLUTION=1920x1080,AUDIO=\"aac\"\r\n1080.m3u8\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=5,RESOLUTION=1280x720,AUDIO=\"aac\"\r\n720.m3u8\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=5,RESOLUTION=1280x720,AUDIO=\"ac3\"\r\n720.m3u8";
    const auto master = parseHls(text);
    CHECK(master.valid && !master.ended && master.variants.size() == 3 && master.subtitles.size() == 1);
    CHECK(master.variants[0].height == 1080 && master.variants[0].bandwidth == 9 && master.variants[0].uri == "1080.m3u8");
    CHECK(master.audio.size() == 3 && master.audio[0].title == "English, stereo" && master.audio[0].isDefault);
    CHECK(master.audio[1].uri == "vi.m3u8?a=1,2" && master.audio[1].language == "vie" && !master.audio[1].isDefault);
    CHECK(master.audio[2].group == "ac3" && master.audio[2].title.empty());
    CHECK(master.subtitles[0].title == "Việt" && master.uris.size() == 8);

    // Reduced to one variant: its own audio, or only one of them
    const auto *variant = pickVariant(master, 720);
    CHECK(variant && variant->audioGroup == "aac" && variant->height == 720);
    auto kept = parseHls(keepVariant(text, *variant));
    CHECK(kept.valid && kept.variants.size() == 1 && kept.variants[0].uri == "720.m3u8" && kept.audio.size() == 2);
    CHECK(kept.uris.size() == 4); // neither the other audio nor the I-frames
    kept = parseHls(keepVariant(text, *variant, "vi.m3u8?a=1,2"));
    CHECK(kept.audio.size() == 1 && kept.audio[0].language == "vie" && kept.variants.size() == 1);
    CHECK(keepVariant(text, *variant, "vi.m3u8?a=1,2").find("In the video") == std::string::npos);

    // Media playlists: finished or live, and byte ranges
    const auto media = parseHls("\xEF\xBB\xBF#EXTM3U\n#EXT-X-TARGETDURATION:20\n#EXT-X-MAP:URI=\"i.mp4\"\n#EXTINF:19.5,\na.m4s\n\n#EXTINF:3,\nb.m4s\n#EXT-X-ENDLIST\n");
    CHECK(media.valid && media.ended && media.targetDuration == 20 && media.map == "i.mp4" && !media.byteRanges);
    CHECK(media.uris.size() == 3 && media.uris[2] == "b.m4s" && media.variants.empty());
    CHECK(!parseHls("#EXTM3U\n#EXTINF:4,\na.ts\n").ended);
    CHECK(parseHls("#EXTM3U\n#EXT-X-BYTERANGE:9@0\na.ts\n").byteRanges);

    // Not playlists, or broken ones
    CHECK(!parseHls("").valid && !parseHls("<html>").valid);
    for (const char *broken : {"#EXTM3U\n#EXT-X-STREAM-INF", "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,URI=\"x", "#EXTM3U\n#EXT-X-MEDIA:,,=,\"\n",
                               "#EXTM3U\n#EXT-X-STREAM-INF:RESOLUTION=x,BANDWIDTH=\n"})
        CHECK(parseHls(broken).valid && parseHls(broken).variants.empty());

    CHECK(languageName("vi") == "Vietnamese" && languageName("ind") == "Indonesian" && languageName("xx") == "xx" && languageCodes().size() == 13);
    CHECK(formatTime(0) == "0:00" && formatTime(245) == "4:05" && formatTime(3723) == "1:02:03");
    return report("hls");
}
