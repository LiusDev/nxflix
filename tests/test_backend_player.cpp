// MpvPlayer playing the backend's wrapped segments through the stream proxy.
// Desktop libmpv, no devices. Needs tools/media/.
#include <curl/curl.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "../src/platform/mpv_player.hpp"
#include "check.hpp"

using namespace pp;
using State = PlaybackSession::State;

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const auto config = parseConfig("{\"serverApi\":\"backend\",\"preferredSubtitleLanguage\":\"vie\",\"serverBaseUrl\":\"" +
                                    std::string(argv[1]) + "\"}").config;
    CurlHttpClient http;
    HlsProxy proxy(config, http);
    BackendMediaProvider provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });
    PlayerOptions options;
    options.audioLanguage = options.subtitleLanguage = "vie";
    options.configDir = "romfs/mpv";
    options.singleSegment = true;
    options.videoOutput = options.audioOutput = "null";
    options.hardwareDecoder = "no";
    MpvPlayer player(options);
    PlaybackSession session(player);
    const CancelFlag go{false};
    const auto &status = player.status();

    auto until = [&](const std::function<bool()> &done) {
        for (int i = 0; i < 2000; ++i) {
            for (const auto &event : player.poll()) session.handle(event);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    auto subtitle = [&] {
        char *text = mpv_get_property_string(player.handle(), "sub-text");
        const std::string out = text ? text : "";
        mpv_free(text);
        return out;
    };
    // Sockets of the proxy that are open or in TIME_WAIT, both ends (Linux only).
    // The console has room for few, so none may outlive its title.
    const auto port = parseUrl(proxy.route({*parseUrl(std::string(argv[1]) + "/"), {}}))->port;
    auto localSockets = [&](bool waiting) {
        char suffix[8], line[256];
        std::snprintf(suffix, sizeof suffix, ":%04X", unsigned(port));
        int count = 0;
        if (std::FILE *f = std::fopen("/proc/net/tcp", "r")) {
            while (std::fgets(line, sizeof line, f)) {
                char local[32], remote[32];
                unsigned state = 0;
                if (std::sscanf(line, " %*d: %31s %31s %x", local, remote, &state) != 3 || state == 0x0A) continue;
                if (std::strstr(local, suffix) || std::strstr(remote, suffix)) count += waiting == (state == 0x06);
            }
            std::fclose(f);
        }
        return count;
    };
    auto check = [&](const char *title, const char *episode, int height, const char *codec) {
        session.resolved(session.begin(), provider.getPlayback(title, episode, height, go));
        CHECK(until([&] { return session.state() == State::Playing && status.position > 0.3 && status.subtitles.size() == 2; }));
        std::printf("%s %s: %s %dp, audio", title, episode, status.codec.c_str(), status.height);
        for (const auto &a : status.audio) std::printf(" %d:%s%s", a.id, a.language.c_str(), a.selected ? "*" : "");
        std::printf("\n");
        CHECK(status.codec == codec && status.height == height);
        // The mock's fMP4 file also carries an unnamed audio track of its own.
        CHECK(status.audio.size() == 2 && status.audio[0].language == "vie" && status.audio[0].selected);
        CHECK(until([&] {
            for (const auto &s : status.subtitles)
                if (s.language == "vie" && s.selected) return true;
            return false;
        }));
        CHECK(until([&] { return status.position > 1.3; }));
        CHECK(subtitle().find("Đêm nay") == 0); // from 1 s to 8 s
        player.seekTo(status.position + 12);
        CHECK(until([&] { return status.position > 11.5; }));
        const double reached = status.position;
        CHECK(until([&] { return status.position > reached + 0.3; })); // still decoding
        CHECK(subtitle().find("Phụ đề") == 0); // from 9 s to 19 s
        player.selectAudio(status.audio.back().id);
        CHECK(until([&] { return status.audio.back().selected; }));
    };
    check("sample-movie", "", 720, "hevc");          // raWa
    check("sample-series", "s1e1", 720, "hevc");     // after IEND
    check("sample-series", "s1e2", 1080, "h264");    // not wrapped
    // A stream that cannot be opened is reported, and does not spoil the next one
    PlaybackSource broken;
    broken.url = proxy.route({*parseUrl(std::string(argv[1]) + "/broken.m3u8"), {{"/broken.m3u8",
        "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\n/apng/rawa/none.m4s\n#EXT-X-ENDLIST\n"}}});
    session.resolved(session.begin(), broken);
    CHECK(until([&] { return session.state() == State::Failed; }));
    for (int i = 0; i < 4; ++i) check("sample-series", i % 2 ? "s1e2" : "s2e1", i % 2 ? 1080 : 720, i % 2 ? "h264" : "hevc");
    CHECK(localSockets(false) > 0); // the count works
    session.cancel();
    CHECK(until([&] { return localSockets(false) == 0; }));
    std::printf("left in TIME_WAIT after 8 titles: %d\n", localSockets(true));
    CHECK(localSockets(true) <= 8);
    check("sample-series", "s1e2", 1080, "h264");
    player.seekTo(status.position + 6);
    CHECK(until([&] { return session.state() == State::Idle; })); // plays to the end
    return report("backend_player");
}
