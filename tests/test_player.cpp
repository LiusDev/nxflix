// MpvPlayer, PlaybackSession, the provider and the network guard together,
// using desktop libmpv with no video or audio device. Needs tools/media/.
#include <arpa/inet.h>
#include <curl/curl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <functional>
#include <thread>

#include "../src/core/http_media_provider.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/mpv_player.hpp"
#include "../src/platform/network_guard.hpp"
#include "check.hpp"

using namespace pp;
using State = PlaybackSession::State;

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const auto config =
        parseConfig("{\"serverBaseUrl\":\"" + std::string(argv[1]) + "\",\"apiKey\":\"test-key\"}").config;
    allowOnlyServer(config.server);

    // Network guard
    {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(uint16_t(config.server.port));
        inet_pton(AF_INET, "192.0.2.1", &to.sin_addr);
        CHECK(connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) == -1 && errno == EACCES);
        inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
        to.sin_port = htons(1);
        CHECK(connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) == -1 && errno == EACCES);
        to.sin_port = htons(uint16_t(config.server.port));
        CHECK(connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) == 0);
        CHECK(sendto(fd, "x", 1, 0, reinterpret_cast<sockaddr *>(&to), sizeof to) == -1 && errno == EACCES);
        close(fd);
        addrinfo *found = nullptr;
        CHECK(getaddrinfo("example.com", "80", nullptr, &found) == EAI_FAIL);
    }

    PlayerOptions options;
    options.audioLanguage = "eng"; // not the stream's default, so the choice is visible
    options.subtitleLanguage = "vi";
    options.configDir = "romfs/mpv";
    options.videoOutput = "null";
    options.audioOutput = "null";
    options.hardwareDecoder = "no";
    MpvPlayer player(options);
    PlaybackSession session(player);
    CurlHttpClient http;
    HttpMediaProvider provider(config, http);
    const CancelFlag go{false};

    auto until = [&](const std::function<bool()> &done, double seconds = 10) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        while (std::chrono::steady_clock::now() < end) {
            for (const auto &event : player.poll()) session.handle(event);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    auto play = [&](const char *id, const char *episode, int height) {
        session.resolved(session.begin(), provider.getPlayback(id, episode, height, go));
    };
    auto playing = [&] { return session.state() == State::Playing; };
    const auto &status = player.status();
    // By language: external files arrive in any order.
    auto subtitle = [&](const std::string &language) {
        for (const auto &t : status.subtitles)
            if (t.language == language) return t;
        return SubtitleTrackInfo{};
    };
    auto subtitleOn = [&](const char *language) { return subtitle(language).selected; };

    // MPEG-TS, two variants, two audio languages, external subtitles
    play("lantern-river", "", 720);
    CHECK(until([&] { return playing() && status.position > 0.3 && status.subtitles.size() == 2; }));
    CHECK(status.height == 720 && status.codec == "h264");
    CHECK(std::fabs(status.duration - 20) < 1);
    CHECK(status.audio.size() == 2);
    for (const auto &a : status.audio) CHECK(a.selected == (a.language == "eng"));
    CHECK(until([&] { return subtitleOn("vie"); }));
    CHECK(!subtitleOn("eng"));

    // Track changes
    for (const auto &a : std::vector<AudioTrackInfo>(status.audio))
        if (a.language == "vie") player.selectAudio(a.id);
    CHECK(until([&] {
        for (const auto &a : status.audio)
            if (a.language == "vie" && a.selected) return true;
        return false;
    }));
    for (size_t i = 0; i < status.subtitles.size(); ++i)
        if (status.subtitles[i].language == "eng") player.selectSubtitle(int(i) + 1);
    CHECK(until([&] { return subtitleOn("eng") && !subtitleOn("vie"); }));
    player.selectSubtitle(0);
    CHECK(until([&] { return !subtitleOn("vie") && !subtitleOn("eng"); }));

    // Pause and seek
    player.togglePause();
    CHECK(until([&] { return status.paused; }));
    player.seekTo(player.status().position + 10);
    CHECK(until([&] { return status.position > 9; }));
    player.togglePause();
    CHECK(until([&] { return !status.paused; }));

    // Replace a running title at once; 1080p this time. Track choices reset.
    play("lantern-river", "", 1080);
    CHECK(until([&] { return playing() && status.height == 1080 && status.subtitles.size() == 2; }));
    CHECK(until([&] { return subtitleOn("vie"); }));

    // Cancel while loading: nothing plays and the session stays idle
    play("harbor-nine", "s1e1", 720);
    session.cancel();
    CHECK(!until([&] { return session.state() != State::Idle; }, 0.7));

    // fMP4 with HEVC, played to the end
    play("paper-moon-garage", "", 720);
    CHECK(until([&] { return playing() && status.position > 0.1; }));
    CHECK(status.codec == "hevc" && status.height == 720);
    player.seekTo(player.status().position + 18.5);
    CHECK(until([&] { return session.state() == State::Idle; }));

    // A stream that is missing fails with a message
    PlaybackSource missing;
    missing.url = config.server.str() + "media/none/x.m3u8";
    session.resolved(session.begin(), missing);
    CHECK(until([&] { return session.state() == State::Failed; }));
    CHECK(session.error().find("Playback failed") != std::string::npos);

    // Exit in the middle of playback: destructors run in reverse order
    play("lantern-river", "", 720);
    CHECK(until(playing));
    return report("player");
}
