// The real UI with a finger alone, but for a few buttons in between. The films
// are those of tests/long_segments.py; the lists are made longer here.
#include <curl/curl.h>
#include <imgui.h>

#include <chrono>
#include <cmath>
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
using Target = TouchInput::Target;

namespace {
std::vector<MediaSummary> filler(const std::string &name, int count) {
    std::vector<MediaSummary> out;
    for (int i = 0; i < count; ++i) {
        MediaSummary title;
        title.id = title.title = name + std::to_string(i);
        out.push_back(title);
    }
    return out;
}

struct Provider : BackendMediaProvider {
    using BackendMediaProvider::BackendMediaProvider;
    std::string opened, played, genre; // read only while nothing is asked for
    std::atomic_int pages{0};
    HomePage getHome(const CancelFlag &cancel) override {
        auto home = BackendMediaProvider::getHome(cancel);
        home.sections.resize(1);
        home.sections[0].ranked = false;
        for (const char *name : {"a", "b", "c", "d"}) home.sections.push_back({name, filler(name, 30)});
        home.genres.clear();
        return home;
    }
    CatalogPage browse(const CatalogQuery &query, const CancelFlag &) override {
        genre = query.genre;
        if (query.type != MediaType::Movie) return {filler("series", 3), false};
        ++pages;
        return {filler("page" + std::to_string(query.page) + "-", 35), query.page < 3};
    }
    std::vector<Genre> getGenres(const CancelFlag &) override {
        std::vector<Genre> out;
        for (int i = 0; i < 40; ++i) out.push_back({"genre" + std::to_string(i), 40 - i, ""});
        return out;
    }
    std::vector<MediaSummary> genreTitles(const std::string &, const CancelFlag &) override { return {}; }
    MediaDetails getTitle(const std::string &id, const CancelFlag &cancel) override {
        opened = id;
        if (id.size() < 3 || id == "many") {
            auto out = id == "m" || id == "s" || id == "many" ? BackendMediaProvider::getTitle(id, cancel) : MediaDetails{};
            out.summary.id = id;
            out.related = filler("more", 30);
            return out;
        }
        MediaDetails out;
        out.summary.id = out.summary.title = id;
        return out;
    }
    PlaybackSource getPlayback(const std::string &id, const std::string &episode, int height, const CancelFlag &cancel,
                               const AudioTrackInfo &audio, int first) override {
        auto out = BackendMediaProvider::getPlayback(id, episode, height, cancel, audio, first);
        played = id + episode;
        return out;
    }
};
} // namespace

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const auto config = parseConfig("{\"serverApi\":\"backend\",\"serverBaseUrl\":\"" + std::string(argv[1]) + "\"}").config;
    CurlHttpClient http;
    HlsProxy proxy(config, http);
    Provider provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });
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
    History history;
    MyList list;
    std::string typed;
    std::unique_ptr<App> app;
    bool newsSeen = false;
    auto start = [&](bool news = false) {
        App::Hooks hooks{[&] { return typed; }, [] { return 720; }, [&](const Settings &s) { settings = s; },
                         [&](const History &h) { history = h; }};
        hooks.saveList = [&](const MyList &l) { list = l; };
        if (news) {
            std::string notes;
            for (int i = 0; i < 60; ++i) notes += "line\n";
            hooks.news = UpdateRecord{"9.9.9", notes};
            hooks.newsSeen = [&] { newsSeen = true; };
        }
        app = std::make_unique<App>(provider, player, std::move(hooks), settings, nullptr, history, list);
    };
    const auto &status = player.status();
    auto frame = [&](Touch touch = {}, unsigned pressed = 0) {
        io.DeltaTime = 1.0f / 60;
        ImGui::NewFrame();
        app->frame(pressed, pressed, touch);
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
    // In frames, because the lists move by the frame, however slow the machine is
    auto wait = [&](double seconds) {
        for (int i = 0; i < int(seconds * 60); ++i) frame();
    };
    auto press = [&](unsigned button) {
        frame({}, button);
        for (int i = 0; i < 3; ++i) frame();
    };
    auto tap = [&](float x, float y) {
        for (int i = 0; i < 4; ++i) frame({true, x, y});
        for (int i = 0; i < 4; ++i) frame();
    };
    auto hold = [&](float x, float y) {
        for (int i = 0; i < 40; ++i) frame({true, x, y});
        for (int i = 0; i < 4; ++i) frame();
    };
    // Slowly at the end, so that nothing is flung
    auto drag = [&](float x, float y, float toX, float toY) {
        for (int i = 0; i <= 10; ++i) frame({true, x + (toX - x) * float(i) / 10, y + (toY - y) * float(i) / 10});
        for (int i = 0; i < 8; ++i) frame({true, toX, toY});
        frame();
    };
    auto fling = [&](float x, float y, float toX, float toY) {
        for (int i = 0; i <= 5; ++i) frame({true, x + (toX - x) * float(i) / 5, y + (toY - y) * float(i) / 5});
        frame();
    };
    // The targets of one size, as they were drawn last
    auto sized = [&](float w, float h) {
        std::vector<Target> out;
        for (const auto &t : app->touch().targets())
            if ((w <= 0 || std::fabs(t.w - w) < 0.5f) && std::fabs(t.h - h) < 0.5f) out.push_back(t);
        return out;
    };
    auto tapOn = [&](const Target &t) { tap(t.x + t.w / 2, t.y + t.h / 2); };
    auto tapPlay = [&] {
        const auto found = sized(0, 60);
        CHECK(!found.empty());
        if (!found.empty()) tapOn(found[0]);
    };
    auto plays = [&](const char *what) {
        return until([&] { return app->playback() == State::Playing && status.position > 0.2; }) && provider.played == what;
    };
    auto drawn = [] { return ImGui::GetDrawData()->TotalVtxCount; };
    auto back = [&] { tap(1170, 40); }; // on a title's page

    // Home: the rows follow the finger and stop at one, and so do the posters
    start();
    wait(1);
    tap(56 + 4 * 154 + 60, 530); // the fifth poster
    wait(0.3);
    CHECK(provider.opened == "never");
    back();
    back(); // tapped twice: the second one finds nothing, least of all Exit
    CHECK(!app->exitRequested());
    drag(600, 600, 600, 330);
    wait(0.7);
    tap(120, 530);
    wait(0.3);
    CHECK(provider.opened == "a0");
    back();
    drag(1000, 530, 300, 530);
    wait(0.5);
    tap(640, 530);
    wait(0.3);
    CHECK(provider.opened == "a8" || provider.opened == "a7");
    back();
    // A button goes on from what is on screen
    press(ButtonA);
    wait(0.3);
    CHECK(provider.opened == "a8" || provider.opened == "a7");
    press(ButtonB);
    fling(1000, 530, 200, 530); // goes on by itself
    wait(1.5);
    tap(640, 530);
    wait(0.3);
    CHECK(provider.opened[0] == 'a' && std::atoi(provider.opened.c_str() + 1) > 12);
    back();
    // Dragged back to the very top, and past it
    drag(600, 330, 600, 700);
    wait(0.7);
    tap(120, 530);
    wait(0.5);
    CHECK(provider.opened == "m");
    back();

    // Held: the menu. Beside it closes it and reaches nothing behind it.
    provider.opened.clear();
    hold(120, 530);
    CHECK(provider.opened.empty() && sized(424, 46).size() == 3);
    tap(120, 530);
    wait(0.2);
    CHECK(provider.opened.empty() && sized(424, 46).empty());
    hold(120, 530);
    if (const auto lines = sized(424, 46); lines.size() == 3) tapOn(lines[1]);
    CHECK(list.has("m"));
    // "My list" is now the first row, but the same title stays in focus and in place
    wait(0.5);
    hold(120, 530);
    if (const auto lines = sized(424, 46); lines.size() == 3) tapOn(lines[1]);
    CHECK(!list.has("m"));

    // The tabs. The grid moves freely, loads more, and a tap opens what is under it.
    const auto tabs = [&] {
        std::vector<Target> out;
        for (const auto &t : sized(0, 80))
            if (t.x < 700) out.push_back(t);
        return out;
    };
    CHECK(tabs().size() == 4);
    tapOn(tabs()[1]);
    wait(0.5);
    const int pages = provider.pages;
    CHECK(pages == 1);
    drag(600, 650, 600, 550);
    wait(0.3);
    auto grid = sized(150, 260);
    CHECK(!grid.empty() && std::fabs(grid[0].y - (150 + 273 - 100)) < 40); // it stays there
    fling(600, 700, 600, 150);
    wait(1.5);
    CHECK(provider.pages > pages);
    grid = sized(150, 260);
    CHECK(!grid.empty());
    if (!grid.empty()) tapOn(grid[0]);
    wait(0.3);
    CHECK(provider.opened.rfind("page", 0) == 0 && provider.opened != "page1-0");
    back();
    // Genres, and back from one
    tapOn(tabs()[3]);
    wait(0.3);
    drag(600, 650, 600, 300);
    wait(0.3);
    const auto genres = sized(278, 156);
    CHECK(!genres.empty());
    if (!genres.empty()) tapOn(genres[0]);
    wait(0.3);
    CHECK(!provider.genre.empty() && provider.genre != "genre0");
    tap(1170, 98); // Back
    wait(0.3);
    CHECK(!sized(278, 156).empty());

    // Search by its button at the top: the second from the right, without Exit
    typed = "harbor";
    std::vector<Target> top;
    for (const auto &t : sized(0, 80))
        if (t.x > 700) top.push_back(t);
    CHECK(top.size() == 3);
    if (top.size() == 3) tapOn(top[1]);
    typed.clear();
    wait(0.3);
    CHECK(sized(150, 260).size() == 3 && sized(278, 156).empty());

    // The settings: a tap changes a line, the arrow goes the other way
    app.reset();
    start();
    wait(1);
    press(ButtonMinus);
    tap(400, 108 + 51 + 20); // Subtitles
    tap(640, 692); // no hint there
    tap(400, 108 + 5 * 51 + 20); // Quality on the TV
    tap(400, 108 + 20);          // Audio language: from the film's own to the next
    const auto arrow = sized(70, 51);
    CHECK(arrow.size() == 1);
    if (!arrow.empty()) tapOn(arrow[0]);
    tap(1200, 692); // Back
    CHECK(!settings.subtitles && settings.dockedHeight == 720 && settings.audioLanguage.empty());
    settings = {};
    app.reset();
    player.setLanguages("eng", "vie", true);
    start();
    wait(1);

    // A title's page: Play, and the film
    tap(120, 530);
    wait(0.5);
    drag(600, 650, 600, 400); // down to "More like this" and to a title there
    wait(0.3);
    if (const auto more = sized(138, 242); !more.empty()) tapOn(more[1]);
    wait(0.3);
    CHECK(provider.opened == "more1");
    back();
    drag(600, 200, 600, 600);
    wait(0.3);
    tapPlay();
    CHECK(plays("m"));
    // A tap shows the controls or hides them; the middle pauses only while they show
    CHECK(until([&] { return drawn() == 0; }));
    tap(640, 200);
    CHECK(drawn() > 0 && !status.paused);
    tap(640, 200);
    CHECK(drawn() == 0);
    tap(640, 350);
    CHECK(drawn() > 0 && !status.paused);
    tap(640, 350);
    CHECK(until([&] { return status.paused; }, 2));
    tap(640, 200); // also while paused
    CHECK(drawn() == 0 && status.paused);
    // Twice at the right: 10 seconds on. Once more at once: another 10.
    wait(0.5);
    const double at = status.position;
    for (int i = 0; i < 3; ++i) tap(1100, 300);
    CHECK(until([&] { return status.position > at + 19 && status.position < at + 21; }, 4));
    wait(0.6);
    for (int i = 0; i < 2; ++i) tap(200, 300);
    CHECK(until([&] { return status.position < at + 11; }, 4));
    wait(0.6);
    // The bar: nothing moves until the finger lifts, and then to where it was
    const double before = status.position;
    for (int i = 0; i <= 40; ++i) frame({true, 200 + 10.0f * float(i), 640});
    CHECK(status.position == before);
    frame();
    const double wanted = (600.0 - 56) / 1168 * status.duration;
    CHECK(until([&] { return std::fabs(status.position - wanted) < 1.5; }, 4));
    // To the far end, but the film stays open
    for (int i = 0; i <= 20; ++i) frame({true, 700 + 28.0f * float(i), 640});
    CHECK(until([&] { return status.position > status.duration - 7; }, 4));
    CHECK(app->playback() == State::Playing);
    for (int i = 0; i < 5; ++i) frame({true, 60, 640});
    CHECK(until([&] { return status.position < 1; }, 4));
    // Stopped in the middle, and then Play held: from the start
    tap(1000, 640);
    CHECK(until([&] { return status.position > 55; }, 4));
    tap(1200, 692);
    CHECK(app->playback() == State::Idle);
    wait(0.3);
    if (const auto buttons = sized(0, 60); !buttons.empty()) hold(buttons[0].x + 40, buttons[0].y + 30);
    CHECK(until([&] { return app->playback() == State::Playing && status.position > 0.2; }) && status.position < 5);
    tap(640, 200);
    if (sized(0, 56).empty()) tap(640, 200);
    tap(640, 350);
    CHECK(until([&] { return status.paused; }, 2));
    // The options, by their hint; beside them closes them
    const auto hints = sized(0, 56);
    CHECK(hints.size() >= 6);
    auto optionsHint = [&] { // before Stop, which is last
        std::vector<Target> out;
        for (const auto &t : app->touch().targets())
            if (t.y == 664) out.push_back(t);
        if (out.size() >= 2) tapOn(out[out.size() - 2]);
    };
    optionsHint();
    CHECK(sized(420, 40).size() > 5);
    if (const auto lines = sized(420, 40); lines.size() > 1) tapOn(lines[1]); // the other audio track
    CHECK(until([&] { return status.audio.size() == 2 && status.audio[1].selected; }, 3));
    CHECK(status.paused);
    tap(400, 350);
    CHECK(sized(420, 40).empty() && status.paused && app->playback() == State::Playing);
    tap(1200, 692); // Stop
    CHECK(app->playback() == State::Idle);
    back();

    // Over a hundred lines: dragged, they stay there, and a tap chooses the right one
    wait(0.3);
    if (const auto row = sized(138, 242); row.size() > 1) tap(56 + 154 + 60, 530);
    wait(0.5);
    if (provider.opened != "many") { // "Continue watching" came first
        back();
        drag(600, 600, 600, 330);
        wait(0.7);
        tap(56 + 154 + 60, 530);
        wait(0.5);
    }
    CHECK(provider.opened == "many");
    tapPlay();
    CHECK(until([&] { return app->playback() == State::Playing && status.subtitles.size() == 66; }));
    tap(640, 200);
    if (sized(0, 56).empty()) tap(640, 200);
    optionsHint();
    for (int i = 0; i < 12; ++i) drag(1000, 640, 1000, 60);
    wait(0.5);
    const auto lines = sized(420, 40);
    CHECK(lines.size() > 8);
    for (int i = 0; i < 4; ++i) drag(1000, 200, 1000, 500); // back up into the subtitles
    wait(0.5);
    if (const auto some = sized(420, 40); some.size() > 6) tapOn(some[5]);
    auto selected = [&] {
        for (size_t i = 0; i < status.subtitles.size(); ++i)
            if (status.subtitles[i].selected) return int(i);
        return -1;
    };
    CHECK(until([&] { return selected() >= 0 && selected() != 60; }, 4));
    std::printf("subtitle %d by touch\n", selected());
    tap(400, 350);
    tap(1200, 692);
    CHECK(app->playback() == State::Idle);
    app.reset();

    // A series: seasons and episodes, on its page and on top of the film
    history = {};
    start();
    wait(1);
    tap(56 + 2 * 154 + 60, 530);
    wait(0.5);
    const auto seasons = sized(0, 54);
    CHECK(seasons.size() == 2);
    CHECK(sized(0, 176).size() == 5);
    CHECK(app->playback() == State::Idle);
    if (seasons.size() == 2) tapOn(seasons[1]);
    CHECK(sized(0, 176).size() == 1);
    if (seasons.size() == 2) tapOn(seasons[0]);
    if (const auto episodes = sized(0, 176); episodes.size() > 1) tapOn(episodes[1]);
    CHECK(plays("ss1e2"));
    if (sized(0, 56).empty()) tap(640, 200);
    {
        std::vector<Target> bottom;
        for (const auto &t : app->touch().targets())
            if (t.y == 664) bottom.push_back(t);
        CHECK(bottom.size() == 8);
        if (bottom.size() == 8) tapOn(bottom[5]); // Episodes
    }
    CHECK(sized(0, 176).size() == 5);
    if (const auto episodes = sized(0, 176); episodes.size() > 3) tapOn(episodes[3]);
    CHECK(plays("ss1e4"));
    // Its end: the next one by the button
    CHECK(until([&] { return app->playback() == State::Idle; }));
    if (const auto next = sized(200, 64); !next.empty()) tapOn(next[0]);
    CHECK(plays("ss1e5"));
    CHECK(until([&] { return app->playback() == State::Idle; }));
    tap(1200, 692); // Stop
    CHECK(!app->keepAwake());
    app.reset();

    history = {};
    // The news scroll, reach nothing behind them, and close
    start(true);
    wait(1);
    provider.opened.clear();
    drag(640, 500, 640, 250);
    tap(120, 530);
    tap(640, 400);
    CHECK(!newsSeen && provider.opened.empty());
    tap(270, 592);
    CHECK(newsSeen);
    wait(0.2);
    tap(120, 530);
    wait(0.5);
    CHECK(provider.opened == "m");
    app.reset();
    return report("touch_ui");
}
