// Drives the real UI with simulated buttons, ImGui without a renderer, desktop
// libmpv without devices, and the mock server. Needs tools/media/.
#include <curl/curl.h>
#include <imgui.h>

#include <chrono>
#include <functional>
#include <memory>
#include <thread>

#include "../src/core/http_media_provider.hpp"
#include "../src/platform/app.hpp"
#include "../src/platform/curl_http_client.hpp"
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
    CurlHttpClient http;
    HttpMediaProvider provider(config, http);

    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280, 720);
    io.Fonts->Build();

    PlayerOptions options;
    options.audioLanguage = "vie";
    options.subtitleLanguage = "vie";
    options.configDir = "romfs/mpv";
    options.videoOutput = options.audioOutput = "null";
    options.hardwareDecoder = "no";
    MpvPlayer player(options);
    std::string typed;
    auto app = std::make_unique<App>(provider, player, App::Hooks{[&] { return typed; }, [] { return 720; }});

    auto frame = [&](unsigned pressed = 0) {
        io.DeltaTime = 1.0f / 60;
        ImGui::NewFrame();
        app->frame(pressed);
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
    auto settle = [&] { until([] { return false; }, 0.4); };
    auto press = [&](unsigned button) {
        frame(button);
        frame();
        frame();
        frame();
    };
    auto pressA = [&] { press(ButtonA); };
    auto down = [&] { press(ButtonDown); };
    auto state = [&] { return app->playback(); };
    const auto &status = player.status();

    // What is new after an update: closed once, and nothing behind it reacts
    bool seen = false;
    app = std::make_unique<App>(provider, player, App::Hooks{[&] { return typed; }, [] { return 720; }, {}, {}, {}, {},
                                                             UpdateRecord{"1.1.0", "One\nTwo"}, [&] { seen = true; }});
    until([] { return false; }, 8); // past the start animation
    frame(ButtonDown);
    CHECK(!seen);
    pressA();
    CHECK(seen && state() == State::Idle);
    // An update installs by itself; a failure can be tried again, and B puts it off
    int tries = 0;
    auto updating = [&](bool works) {
        app = std::make_unique<App>(provider, player, App::Hooks{
            [&] { return typed; }, [] { return 720; }, {}, {}, [](const CancelFlag &) { return Release{"1.2.0", "", "", "", 1}; },
            [&, works](const Release &, std::atomic_int &percent, const CancelFlag &) {
                percent = 50;
                if (++tries == 1 || !works) throw ProviderError("no space");
            }});
        until([&] { return tries > 0; }, 10);
        until([] { return false; }, 0.3);
    };
    updating(true);
    CHECK(tries == 1 && !app->exitRequested());
    pressA();
    CHECK(until([&] { return app->exitRequested(); }) && app->updateReady() && tries == 2);
    tries = 0;
    updating(false);
    press(ButtonB);
    until([] { return false; }, 0.3);
    CHECK(tries == 1 && !app->exitRequested() && !app->updateReady());
    app = std::make_unique<App>(provider, player, App::Hooks{[&] { return typed; }, [] { return 720; }});

    // Home -> first movie -> Play, without touching the d-pad first
    settle();
    pressA();
    settle();
    CHECK(state() == State::Idle);
    pressA();
    CHECK(until([&] { return state() == State::Playing && status.subtitles.size() == 2; }));
    CHECK(status.codec == "h264" && !status.paused);

    // Pause, seek, and track menu
    pressA();
    CHECK(until([&] { return status.paused; }));
    press(ButtonRight);
    CHECK(until([&] { return status.position > 8; }));
    press(ButtonX);
    settle();
    down();
    pressA(); // second audio track; must not toggle pause
    CHECK(until([&] { return status.audio.size() == 2 && status.audio[1].selected; }));
    CHECK(status.paused);
    press(ButtonB); // closes the menu only
    CHECK(state() == State::Playing);
    press(ButtonB);
    CHECK(state() == State::Idle);

    // Series via search, second episode; it is HEVC without a hardware decoder
    typed = "harbor";
    press(ButtonB); // details -> home
    press(ButtonY);
    settle();
    pressA();
    settle();
    down(); // season
    down(); // episodes
    press(ButtonRight);
    pressA();
    CHECK(until([&] { return state() == State::Playing && status.codec == "hevc"; }));
    CHECK(until([&] { return state() == State::Failed; }, 5));
    press(ButtonB);
    CHECK(state() == State::Idle);

    // Focus is still on that episode, so A plays it again
    settle();
    pressA();
    CHECK(until([&] { return state() == State::Playing && status.codec == "hevc"; }));
    press(ButtonB);

    // Season 2, then leave while the episode is still opening
    press(ButtonR);
    settle();
    pressA();
    CHECK(state() != State::Idle);
    press(ButtonB);
    CHECK(state() == State::Idle);
    CHECK(!until([&] { return state() != State::Idle; }, 0.5));

    // A missing stream shows an error
    typed = "broken";
    press(ButtonB); // details -> search results
    press(ButtonY);
    settle();
    pressA();
    settle();
    pressA();
    CHECK(until([&] { return state() == State::Failed; }));
    press(ButtonB);

    // Exit during playback
    typed = "đèn";
    press(ButtonB);
    press(ButtonY);
    settle();
    pressA();
    settle();
    pressA();
    CHECK(until([&] { return state() == State::Playing; }));
    CHECK(!app->exitRequested());
    press(ButtonPlus);
    CHECK(app->exitRequested());
    app.reset();

    ImGui::NewFrame();
    drawConfigErrors("/x/config.json", {"100% %s broken"});
    ImGui::Render();
    ImGui::DestroyContext();
    return report("ui");
}
