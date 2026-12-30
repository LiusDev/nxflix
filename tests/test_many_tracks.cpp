// A film with 62 audio tracks and 66 subtitles: run by tests/long_segments.py.
#include <curl/curl.h>
#include <pthread.h>

#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "../src/platform/mpv_player.hpp"
#include "check.hpp"

using namespace pp;
using State = PlaybackSession::State;

// Detached threads need help on the console: see thread_detach.hpp.
static std::atomic_int detached{0};
extern "C" int pthread_detach(pthread_t) {
    ++detached;
    return 0;
}

static int threads() {
    int count = 0;
    char line[256];
    if (std::FILE *f = std::fopen("/proc/self/status", "r")) {
        while (std::fgets(line, sizeof line, f)) std::sscanf(line, "Threads: %d", &count);
        std::fclose(f);
    }
    return count;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const auto config = parseConfig("{\"serverApi\":\"backend\",\"preferredAudioLanguage\":\"eng\",\"serverBaseUrl\":\"" +
                                    std::string(argv[1]) + "\"}").config;
    CurlHttpClient http;
    HlsProxy proxy(config, http);
    BackendMediaProvider provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });
    int most = 0;
    {
        PlayerOptions options;
        options.audioLanguage = "eng";
        options.subtitleLanguage = "vie";
        options.configDir = "romfs/mpv";
        options.singleSegment = true;
        options.videoOutput = options.audioOutput = "null";
        options.hardwareDecoder = "no";
        MpvPlayer player(options);
        PlaybackSession session(player);
        const CancelFlag go{false};
        const auto &status = player.status();
        auto until = [&](const std::function<bool()> &done, int seconds = 25) {
            for (int i = 0; i < seconds * 200; ++i) {
                for (const auto &event : player.poll()) session.handle(event);
                if (i % 10 == 0) most = std::max(most, threads());
                if (done()) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return false;
        };
        auto shown = [&] {
            char *text = mpv_get_property_string(player.handle(), "sub-text");
            const std::string out = text ? text : "";
            mpv_free(text);
            return out;
        };
        const auto start = std::chrono::steady_clock::now();
        const auto source = provider.getPlayback("many", "", 720, go);
        session.resolved(session.begin(), source);
        CHECK(until([&] { return session.state() == State::Playing && status.position > 0.1; }));
        std::printf("first picture after %.1f s\n",
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        CHECK(until([&] { return shown() == "text 60"; }, 10)); // Vietnamese
        CHECK(status.subtitles.size() == 66);
        CHECK(status.audio.size() == 1 && status.audio[0].language == "eng" && status.audio[0].selected);
        std::printf("connections %d, most threads %d\n", proxy.accepted(), most);

        // One that must be loaded, one that has been, a broken one, and none
        player.selectSubtitle(4);
        CHECK(until([&] { return shown() == "text 3"; }, 10));
        player.selectSubtitle(61);
        CHECK(until([&] { return shown() == "text 60"; }, 10));
        player.selectSubtitle(10);
        CHECK(status.subtitles.size() == 66 && status.subtitles[9].selected);
        CHECK(until([&] { return !status.subtitles[9].selected; }, 10));
        CHECK(status.subtitles.size() == 66 && status.subtitles[60].selected);
        // The last of several quick choices wins, whichever arrives last
        for (const int number : {20, 21, 22}) player.selectSubtitle(number);
        CHECK(until([&] { return shown() == "text 21"; }, 10));
        player.selectSubtitle(30);
        player.selectSubtitle(0);
        until([] { return false; }, 1);
        CHECK(shown().empty());

        // Another audio track, at the same place
        auto other = provider.getPlayback("many", "", 720, go, source.audio.empty() ? AudioTrackInfo{} : source.audio[7]);
        other.resume.position = 30;
        other.resume.subtitle = 4;
        session.resolved(session.begin(), other);
        CHECK(until([&] { return session.state() == State::Playing && status.position > 30.2; }));
        CHECK(status.audio.size() == 1 && status.audio[0].language == "qah" && status.audio[0].selected);
        CHECK(until([&] { return shown() == "text 3"; }, 10));
        session.cancel();
    }
    std::printf("threads detached by mpv: %d\n", detached.load());
    return report("many_tracks");
}
