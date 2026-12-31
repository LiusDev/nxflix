// The playback screen on the stream made by tests/long_segments.py: holding the
// seek buttons, docking, and the options menu.
#include <curl/curl.h>
#include <imgui.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/platform/app.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "check.hpp"
#include "deafen.hpp"

using namespace pp;
using State = PlaybackSession::State;

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const auto config = parseConfig("{\"serverApi\":\"backend\",\"serverBaseUrl\":\"" + std::string(argv[1]) + "\"}").config;
    CurlHttpClient http;
    HlsProxy proxy(config, http);
    struct Counting : BackendMediaProvider {
        using BackendMediaProvider::BackendMediaProvider;
        std::atomic_int resolved{0}, asked{0};
        PlaybackSource getPlayback(const std::string &id, const std::string &episode, int height, const CancelFlag &cancel,
                                   const AudioTrackInfo &audio, int first) override {
            ++asked;
            auto out = BackendMediaProvider::getPlayback(id, episode, height, cancel, audio, first);
            ++resolved;
            return out;
        }
    } provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });
    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280, 720);
    io.Fonts->Build();
    PlayerOptions options;
    options.audioLanguage = options.subtitleLanguage = "vie";
    options.configDir = "romfs/mpv";
    options.singleSegment = true;
    options.videoOutput = options.audioOutput = "null";
    options.hardwareDecoder = "no";
    MpvPlayer player(options);
    int screen = 200, saved = 0, docked = 0;
    const std::string title = "m"; // in long_segments.py
    History kept;
    App app(provider, player, App::Hooks{[] { return ""; }, [&] { return screen; },
                                         [&](const Settings &s) { saved = s.subtitlePercent; docked = s.dockedHeight; },
                                         [&](const History &h) { kept = h; }, {}, {}, {}, {}, {}, {}, [&] { return proxy.refused(); }}, Settings{125});
    const auto &status = player.status();

    auto frame = [&](unsigned pressed = 0, unsigned held = 0) {
        io.DeltaTime = 1.0f / 60;
        ImGui::NewFrame();
        app.frame(pressed, held | pressed);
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
    auto press = [&](unsigned button) {
        frame(button);
        frame();
        frame();
        frame();
    };
    auto pressA = [&] { press(ButtonA); };
    auto scale = [&] {
        double value = 0;
        mpv_get_property(player.handle(), "sub-scale", MPV_FORMAT_DOUBLE, &value);
        return value;
    };
    auto selected = [](const auto &tracks) {
        for (size_t i = 0; i < tracks.size(); ++i)
            if (tracks[i].selected) return int(i);
        return -1;
    };

    auto show = [&](const char *when) {
        std::printf("%s: %.1f s, %dp%s, audio", when, status.position, status.height, status.paused ? " paused" : "");
        for (const auto &a : status.audio) std::printf(" %d:%s%s", a.id, a.language.c_str(), a.selected ? "*" : "");
        std::printf(", subtitles");
        for (const auto &t : status.subtitles) std::printf(" %d:%s%s", t.id, t.language.c_str(), t.selected ? "*" : "");
        std::printf("\n");
    };
    until([] { return false; }, 0.5);
    pressA();
    // The stream is ready before Play is pressed, and is not asked for again
    CHECK(until([&] { return provider.resolved == 1; }));
    CHECK(app.playback() == State::Idle);
    until([] { return false; }, 0.5);
    CHECK(provider.resolved == 1);
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.2 && selected(status.subtitles) == 0; }));
    CHECK(provider.resolved == 1);
    show("opened");
    CHECK(status.height == 180 && scale() == 1.25);
    // Louder in the hand only, and the filter is one mpv accepts
    auto filter = [&] {
        char *text = mpv_get_property_string(player.handle(), "af");
        const std::string out = text ? text : "";
        mpv_free(text);
        return out;
    };
    CHECK(filter().find("volume=8dB") != std::string::npos && status.audio.size() == 2);

    // Three quick taps make one seek of 30 seconds
    for (int i = 0; i < 3; ++i) press(ButtonRight);
    CHECK(until([&] { return status.position > 30; }));
    CHECK(status.position < 33);
    // Holding goes back step by step, but not past the start; nothing moves until release
    pressA();
    CHECK(until([&] { return status.paused; }));
    until([] { return false; }, 0.3);
    // Up hides the controls at once, also while paused; the next button shows them
    const auto drawn = [] { return ImGui::GetDrawData()->TotalVtxCount; };
    CHECK(drawn() > 0);
    frame(ButtonUp);
    CHECK(drawn() == 0 && status.paused);
    until([] { return false; }, 0.3);
    CHECK(drawn() == 0);
    press(ButtonUp);
    CHECK(drawn() > 0);
    const double before = status.position;
    frame(ButtonLeft);
    for (int i = 0; i < 60; ++i) frame(0, ButtonLeft);
    CHECK(status.position == before);
    CHECK(until([&] { return status.position < 1; }));
    // Holding R stops short of the end
    frame(ButtonR);
    for (int i = 0; i < 60; ++i) frame(0, ButtonR);
    CHECK(until([&] { return status.position > 74; }));
    CHECK(app.playback() == State::Playing && status.position < 76);

    // The options menu: English audio, no subtitles, normal size
    press(ButtonX);
    until([] { return false; }, 0.3);
    pressA(); // the first audio track
    CHECK(until([&] { return selected(status.audio) == 0; }));
    for (int i = 0; i < 2; ++i) press(ButtonDown);
    pressA();
    CHECK(until([&] { return selected(status.subtitles) == -1; }));
    for (int i = 0; i < 4; ++i) press(ButtonDown);
    pressA();
    CHECK(until([&] { return scale() == 1; }) && saved == 100);
    // Quality is the last choice. In the hand there is only 720p, and choosing it
    // says nothing about the TV; docked, both can be chosen.
    for (int i = 0; i < 9; ++i) press(ButtonDown);
    docked = 0;
    pressA();
    CHECK(docked == 0);
    screen = 1080;
    for (int i = 0; i < 3; ++i) press(ButtonDown);
    pressA();
    CHECK(docked == 720);
    press(ButtonUp);
    pressA();
    CHECK(docked == 1080);
    screen = 200;
    press(ButtonB);
    CHECK(app.playback() == State::Playing);

    // Docking: the same place, tracks and pause at the larger size, and back
    for (const int height : {360, 180}) {
        const double at = status.position;
        screen = height + 20;
        CHECK(until([&] { return app.playback() == State::Playing && status.height == height && status.position > 1; }));
        CHECK(until([&] { return status.paused && status.position > at - 0.5 && status.subtitles.size() == 2; }));
        until([] { return false; }, 0.5);
        show("other screen");
        CHECK(status.paused && status.position < at + 0.5);
        CHECK(selected(status.audio) == 0 && selected(status.subtitles) == -1);
    }
    // A brief change is ignored, and playback goes on after all this
    screen = 400;
    until([] { return false; }, 0.3);
    screen = 200;
    pressA();
    const double at = status.position;
    CHECK(until([&] { return !status.paused && status.position > at + 1; }));
    CHECK(status.height == 180);

    // Stopping by mistake: the title goes on from a few seconds earlier
    for (int i = 0; i < 3; ++i) press(ButtonLeft);
    CHECK(until([&] { return status.position < at - 20 && !status.seeking; }));
    until([] { return false; }, 1);
    const double left = status.position;
    press(ButtonB);
    CHECK(app.playback() == State::Idle && kept.find(title, "") && std::abs(kept.find(title, "")->position - left) < 1);
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.2; }));
    show("resumed");
    CHECK(status.position > left - 6 && status.position < left - 3);
    press(ButtonB);
    press(ButtonX); // start over
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.2; }));
    CHECK(status.position < 5);
    press(ButtonB);
    CHECK(app.playback() == State::Idle && kept.find(title, "")); // too early to replace the place

    // Dozens of tracks: the menu reaches all of them, also two with one label
    press(ButtonB);
    press(ButtonDown);
    press(ButtonRight);
    pressA();
    until([] { return false; }, 0.5);
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.5 && status.subtitles.size() == 66; }));
    show("many tracks");
    CHECK(status.audio.size() == 1 && status.audio[0].language == "qaa" && proxy.accepted() < 60);
    const double place = status.position;
    press(ButtonX);
    for (int i = 0; i < 9; ++i) press(ButtonDown); // past the twins, 6th and 7th
    pressA();
    CHECK(until([&] { return status.audio.size() == 1 && status.audio[0].language == "qaj" && status.position > place; }));
    CHECK(app.playback() == State::Playing && status.position < place + 6);
    press(ButtonR); // Subtitles
    for (int i = 0; i < 3; ++i) press(ButtonDown);
    pressA();
    CHECK(until([&] { return selected(status.subtitles) == 2 && status.subtitles[2].id > 0; }));
    frame(ButtonDown);
    for (int i = 0; i < 60; ++i) frame(0, ButtonDown); // held
    pressA();
    CHECK(until([&] { return selected(status.subtitles) > 8; }));
    // The quality changes, and the chosen tracks stay
    const int text = selected(status.subtitles);
    press(ButtonL);
    press(ButtonL);
    pressA();
    CHECK(until([&] { return status.audio.size() == 1 && status.audio[0].language == "qaa"; }));
    CHECK(until([&] { return selected(status.subtitles) == text && status.subtitles[size_t(text)].id > 0; }));
    press(ButtonB);
    press(ButtonB);

    // The settings page: English audio and no subtitles, from the next film on
    CHECK(app.playback() == State::Idle);
    press(ButtonB);
    press(ButtonMinus);
    press(ButtonRight); // from the film's own to Vietnamese
    press(ButtonRight); // and to English
    press(ButtonDown);
    pressA(); // subtitles off
    for (int i = 0; i < 4; ++i) press(ButtonDown);
    docked = 0;
    pressA(); // quality on the TV
    CHECK(docked == 0); // saved on leaving
    press(ButtonB);
    CHECK(docked == 720);
    pressA();
    until([] { return false; }, 0.5);
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.2 && status.audio.size() == 1; }));
    CHECK(status.audio[0].language == "eng" && status.subtitles.size() == 66);
    until([] { return false; }, 1);
    CHECK(selected(status.subtitles) == -1);
    press(ButtonB);
    // Back on, in Vietnamese
    press(ButtonB);
    press(ButtonMinus);
    press(ButtonDown);
    pressA();
    press(ButtonDown);
    press(ButtonRight);
    press(ButtonMinus);
    until([] { return false; }, 1); // the lists load again
    press(ButtonDown);
    press(ButtonRight);
    pressA();
    until([] { return false; }, 0.5);
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && selected(status.subtitles) == 60 && status.subtitles[60].id > 0; }));
    press(ButtonB);

    // A server that refuses in the middle of the film: on to the third source,
    // since the second refuses too, from the same place
    press(ButtonB);
    press(ButtonDown);
    for (int i = 0; i < 4; ++i) press(ButtonLeft);
    for (int i = 0; i < 3; ++i) press(ButtonRight);
    pressA();
    until([] { return false; }, 0.5);
    int asked = provider.resolved;
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.2 && status.duration > 70 && provider.resolved >= asked + 2; }, 20));
    CHECK(until([&] { return status.position > 2; }));
    CHECK(app.playback() == State::Playing && provider.resolved == asked + 2);
    show("third source");
    press(ButtonB);
    CHECK(app.playback() == State::Idle);
    // No source left: an error within seconds, which stays, and B leaves it
    press(ButtonB);
    press(ButtonRight);
    pressA();
    until([] { return false; }, 0.5);
    asked = provider.resolved;
    pressA();
    CHECK(until([&] { return app.playback() == State::Failed; }, 5));
    CHECK(provider.resolved == asked + 1);
    CHECK(!until([&] { return app.playback() != State::Failed; }, 1));
    press(ButtonB);
    CHECK(app.playback() == State::Idle);
    // Refused before Play was pressed: the error comes at once, without asking again
    press(ButtonB);
    press(ButtonRight);
    pressA();
    until([] { return false; }, 1);
    const int askedBefore = provider.asked;
    frame(ButtonA);
    CHECK(app.playback() == State::Failed && provider.asked == askedBefore);
    press(ButtonB);
    // And the next film plays
    press(ButtonB);
    for (int i = 0; i < 5; ++i) press(ButtonLeft);
    pressA();
    until([] { return false; }, 0.5);
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.2; }));
    press(ButtonB);

    // The app's own proxy dies while a stream waits for Play: it opens all the same
    until([] { return false; }, 1);
    deafen(std::atoi(proxy.route({*parseUrl(std::string(argv[1]) + "/"), {}, true}).c_str() + 17));
    asked = provider.asked;
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.2; }));
    CHECK(provider.asked == asked + 1);
    press(ButtonB);
    // What the stream before was refused does not count against the next one
    until([] { return false; }, 1);
    asked = provider.asked;
    CancelFlag go{false};
    CHECK(http.get(proxy.route({*parseUrl(std::string(argv[1]) + "/no.webp"), {}}), {}, go).status == 403);
    pressA();
    CHECK(until([&] { return app.playback() == State::Playing && status.position > 0.2; }));
    CHECK(provider.asked == asked + 1);
    press(ButtonB);
    return report("playback_ui");
}
