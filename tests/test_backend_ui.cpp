// The real UI on the backend API: home, details, episodes, search, playback.
// Simulated buttons, desktop libmpv without devices. Needs tools/media/.
#include <curl/curl.h>
#include <imgui.h>

#include <chrono>
#include <functional>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/platform/app.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "check.hpp"

using namespace pp;
using State = PlaybackSession::State;

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const auto config = parseConfig("{\"serverApi\":\"backend\",\"serverBaseUrl\":\"" + std::string(argv[1]) + "\"}").config;
    CurlHttpClient http;
    HlsProxy proxy(config, http);
    BackendMediaProvider provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });

    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1920, 1080);
    io.Fonts->Build();

    PlayerOptions options;
    options.audioLanguage = options.subtitleLanguage = "vie";
    options.configDir = "romfs/mpv";
    options.singleSegment = true;
    options.videoOutput = options.audioOutput = "null";
    options.hardwareDecoder = "no";
    MpvPlayer player(options);
    std::string typed;
    // 1080p is H.264. The app rightly refuses the 720p HEVC without nvtegra.
    App app(provider, player, App::Hooks{[&] { return typed; }, [] { return 1080; }});

    auto frame = [&](unsigned pressed = 0) {
        io.DeltaTime = 1.0f / 60;
        ImGui::NewFrame();
        app.frame(pressed);
        ImGui::Render();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    };
    auto until = [&](const std::function<bool()> &done, double seconds = 10) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        while (std::chrono::steady_clock::now() < end) {
            frame();
            if (done()) return true;
        }
        return false;
    };
    auto settle = [&] { until([] { return false; }, 0.5); };
    auto press = [&](unsigned button) {
        frame(button);
        frame();
        frame();
        frame();
    };
    auto pressA = [&] { press(ButtonA); };
    const auto &status = player.status();
    auto plays = [&] {
        return until([&] {
            return app.playback() == State::Playing && status.position > 0.2 && status.subtitles.size() == 2;
        });
    };

    settle();
    pressA(); // the first film
    settle();
    pressA(); // Play
    CHECK(plays());
    CHECK(status.codec == "h264" && status.height == 1080 && status.audio.size() == 2);
    press(ButtonB);
    CHECK(app.playback() == State::Idle);

    typed = "series"; // search, then the second episode
    press(ButtonB);
    press(ButtonY); // the search screen, then the system keyboard
    press(ButtonY);
    settle();
    pressA();
    settle();
    press(ButtonDown); // season
    press(ButtonDown); // episodes
    press(ButtonRight);
    pressA();
    CHECK(plays());
    press(ButtonB);
    CHECK(app.playback() == State::Idle);

    settle();
    press(ButtonR); // season 2
    settle();
    pressA();
    CHECK(plays());
    press(ButtonB);

    // The tabs: this mock ignores the filters and lists nothing, but must not fail
    press(ButtonB);
    for (int i = 0; i < 4; ++i) {
        press(ButtonR);
        settle();
    }
    CHECK(app.playback() == State::Idle);
    pressA(); // no genres: nothing to open
    for (int i = 0; i < 3; ++i) press(ButtonL);
    settle();
    pressA(); // home again, the first film
    settle();
    pressA();
    CHECK(plays());
    press(ButtonB);
    return report("backend_ui");
}
