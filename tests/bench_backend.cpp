// How long the backend path takes to open and to seek. Run through
// tests/bench.py, which simulates a Wi-Fi link. Timings are for comparison
// only: desktop libmpv, software decoding.
#include <curl/curl.h>

#include <chrono>
#include <functional>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "../src/platform/mpv_player.hpp"

using namespace pp;
using Clock = std::chrono::steady_clock;

int main(int argc, char **argv) {
    if (argc != 5) return 2; // server, title, episode or "-", height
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
    auto ms = [](Clock::time_point since) {
        return int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - since).count());
    };
    auto until = [&](const std::function<bool()> &done) {
        for (int i = 0; i < 10000; ++i) {
            for (const auto &event : player.poll()) session.handle(event);
            if (done()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::printf("TIMED OUT ");
    };
    const std::string episode = std::string(argv[3]) == "-" ? "" : argv[3];
    const auto start = Clock::now();
    const auto source = provider.getPlayback(argv[2], episode, std::atoi(argv[4]), go);
    const int resolved = ms(start);
    session.resolved(session.begin(), source);
    until([&] { return session.state() == PlaybackSession::State::Playing && player.status().position > 0.02; });
    const int playing = ms(start);
    const auto seek = Clock::now();
    player.seekTo(player.status().position + 14);
    until([&] { return player.status().position > 13; });
    const double at = player.status().position;
    until([&] { return player.status().position > at + 0.02; });
    std::printf("%s %s %sp: resolved %d ms, playing %d ms, seek %d ms, %d local connections\n", argv[2], argv[3], argv[4], resolved, playing, ms(seek), proxy.accepted());
}
