// Watching a series: Home's own rows, the next episode, the list of episodes on
// top of the film, and subtitles after going back. On tests/long_segments.py.
#include <curl/curl.h>
#include <imgui.h>

#include <chrono>
#include <functional>
#include <memory>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/platform/app.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "check.hpp"

using namespace pp;
using State = PlaybackSession::State;

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const auto config = parseConfig("{\"serverApi\":\"backend\",\"serverBaseUrl\":\"" + std::string(argv[1]) + "\"}").config;
    CurlHttpClient http;
    HlsProxy proxy(config, http);
    struct Watching : BackendMediaProvider {
        using BackendMediaProvider::BackendMediaProvider;
        std::string last; // read only while nothing is being resolved
        PlaybackSource getPlayback(const std::string &id, const std::string &episode, int height, const CancelFlag &cancel,
                                   const AudioTrackInfo &audio, int first) override {
            auto out = BackendMediaProvider::getPlayback(id, episode, height, cancel, audio, first);
            last = id + episode;
            return out;
        }
    } provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });
    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280, 720);
    io.Fonts->Build();
    PlayerOptions options;
    options.audioLanguage = "eng";
    options.subtitleLanguage = "vie";
    options.configDir = "romfs/mpv";
    options.singleSegment = true;
    options.videoOutput = options.audioOutput = "null";
    options.hardwareDecoder = "no";
    MpvPlayer player(options);
    Settings settings;
    settings.audioLanguage = "eng";
    settings.subtitleLanguage = "vie";
    player.setLanguages("eng", "vie", true);
    History history;
    MyList list;
    std::unique_ptr<App> app;
    auto start = [&] {
        App::Hooks hooks{[] { return ""; }, [] { return 720; }, [&](const Settings &s) { settings = s; },
                         [&](const History &h) { history = h; }};
        hooks.saveList = [&](const MyList &l) { list = l; };
        app = std::make_unique<App>(provider, player, std::move(hooks), settings, nullptr, history, list);
    };
    const auto &status = player.status();
    auto frame = [&](unsigned pressed = 0) {
        io.DeltaTime = 1.0f / 60;
        ImGui::NewFrame();
        app->frame(pressed, pressed);
        ImGui::Render();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    };
    auto until = [&](const std::function<bool()> &done, double seconds = 12) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        while (std::chrono::steady_clock::now() < end) {
            frame();
            if (done()) return true;
        }
        return false;
    };
    auto wait = [&](double seconds) { until([] { return false; }, seconds); };
    auto press = [&](unsigned button) {
        frame(button);
        for (int i = 0; i < 3; ++i) frame();
    };
    auto plays = [&](const char *what) {
        return until([&] { return app->playback() == State::Playing && status.position > 0.2; }) && provider.last == what;
    };
    auto audio = [&] {
        for (const auto &a : status.audio)
            if (a.selected) return a.language;
        return std::string();
    };
    auto subtitle = [&] {
        for (const auto &s : status.subtitles)
            if (s.selected) return s.language;
        return std::string();
    };

    // Keep a film for later, from its page and from the menu on a poster
    start();
    wait(0.5);
    press(ButtonA);
    wait(0.5);
    press(ButtonRight);
    press(ButtonA);
    CHECK(list.has("m") && app->playback() == State::Idle);
    press(ButtonA);
    CHECK(!list.has("m"));
    press(ButtonB);
    press(ButtonRight);
    press(ButtonRight);
    press(ButtonX); // the series: details, my list, reload
    press(ButtonDown);
    press(ButtonA);
    CHECK(list.has("s"));

    // The first episode, to its end; the choices made in it hold for the next,
    // which has its tracks in another order
    press(ButtonA); // focus stayed on the series
    wait(0.5);
    press(ButtonA);
    CHECK(plays("ss1e1"));
    CHECK(audio() == "eng" && until([&] { return subtitle() == "vie"; }));
    press(ButtonX);
    press(ButtonDown);
    press(ButtonA); // Vietnamese
    press(ButtonDown);
    press(ButtonA); // no subtitles
    press(ButtonB);
    CHECK(until([&] { return audio() == "vie" && subtitle().empty(); }, 2));
    CHECK(until([&] { return app->playback() == State::Idle; }));
    CHECK(app->keepAwake() && history.episodeOf("s") == "s1e2");
    wait(3);
    CHECK(app->playback() == State::Idle && app->keepAwake()); // counting down
    CHECK(plays("ss1e2"));
    CHECK(until([&] { return audio() == "vie" && subtitle().empty(); }, 2));

    // Another episode from the list on top of the film
    press(ButtonDown);
    CHECK(app->playback() == State::Playing);
    press(ButtonRight);
    press(ButtonRight);
    press(ButtonA);
    CHECK(plays("ss1e4"));
    press(ButtonDown);
    press(ButtonR); // season 2
    press(ButtonB); // changed my mind
    CHECK(app->playback() == State::Playing && provider.last == "ss1e4");
    // At the end, not waiting for the countdown, and then stopping there
    CHECK(until([&] { return app->playback() == State::Idle; }));
    press(ButtonA);
    CHECK(plays("ss1e5"));
    CHECK(until([&] { return app->playback() == State::Idle; }));
    press(ButtonB);
    CHECK(!app->keepAwake());
    wait(9);
    CHECK(app->playback() == State::Idle);
    press(ButtonA); // still on the title's page, at the next episode
    CHECK(plays("ss2e1"));
    press(ButtonB);

    // Home after a new start: the series is first, and plays at once; the next
    // episode is in season 2, the last one
    app.reset();
    start();
    CHECK(history.going().size() == 1 && history.going()[0].season == 2 && history.going()[0].number == 1);
    wait(1);
    press(ButtonA);
    CHECK(plays("ss2e1"));
    CHECK(until([&] { return app->playback() == State::Idle; }));
    CHECK(!app->keepAwake() && history.going().empty()); // nothing follows
    app.reset();

    // Three episodes in a row by themselves, then the question
    history = {};
    list = {};
    start();
    wait(0.5);
    press(ButtonRight);
    press(ButtonRight);
    press(ButtonA);
    wait(0.5);
    press(ButtonA);
    CHECK(plays("ss1e1"));
    for (const char *next : {"ss1e2", "ss1e3", "ss1e4"})
        CHECK(until([&] { return app->playback() == State::Playing && provider.last == next; }, 20));
    CHECK(until([&] { return app->playback() == State::Idle; }));
    CHECK(!app->keepAwake()); // the console may sleep
    wait(9);
    CHECK(app->playback() == State::Idle);
    press(ButtonA);
    CHECK(plays("ss1e5"));
    press(ButtonB);

    // Without subtitles, going back a little shows them until the same place
    press(ButtonB);
    app.reset();
    history = {};
    settings.subtitles = false;
    player.setLanguages("eng", "vie", false);
    start();
    wait(0.5);
    press(ButtonA);
    wait(0.5);
    press(ButtonA);
    CHECK(plays("m") && subtitle().empty());
    press(ButtonR);
    CHECK(until([&] { return status.position > 60.5; }) && subtitle().empty());
    press(ButtonLeft);
    CHECK(until([&] { return status.position < 56 && subtitle() == "vie"; }, 4));
    CHECK(until([&] { return subtitle().empty(); }, 16));
    CHECK(status.position > 61 && status.position < 66);
    // Far back is something else, and so is the menu
    press(ButtonL);
    CHECK(until([&] { return status.position < 10; }, 4));
    wait(1);
    CHECK(subtitle().empty());
    press(ButtonB);

    // Removed from "Continue watching", but not forgotten
    history.watched("m", {"", 40, 80}, "");
    app.reset();
    start();
    wait(1);
    press(ButtonX);
    for (int i = 0; i < 4; ++i) press(ButtonDown); // resume, start over, details, my list
    press(ButtonA);
    CHECK(history.going().empty() && history.find("m", ""));
    app.reset();
    return report("series_ui");
}
