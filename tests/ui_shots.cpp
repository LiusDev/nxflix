// Draws the real UI on a real backend server without a screen, and saves
// pictures of it: ui_shots SERVER DIRECTORY [HEIGHT [plain]]. Not a test; look at them.
#include <curl/curl.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/platform/app.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "../src/platform/ui_draw.hpp"

using namespace pp;

namespace {
struct Texture {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;
};

struct Textures : ITextures {
    Texture items[imageKinds][96];
    int puts = 0;
    int slots(ImageKind kind) const override { return kind == ImageKind::Poster ? 96 : kind == ImageKind::Still ? 48 : 5; }
    ImTextureID put(ImageKind kind, int slot, const uint8_t *rgba) override {
        auto &t = items[int(kind)][slot];
        t.width = imageSize(kind).width;
        t.height = imageSize(kind).height;
        t.rgba.assign(rgba, rgba + t.width * t.height * 4);
        ++puts;
        return &t;
    }
};

// ImGui's triangles, the way the GPU draws them: linear filter, alpha blending.
void save(const std::string &path) {
    const auto *data = ImGui::GetDrawData();
    const int width = int(data->DisplaySize.x), height = int(data->DisplaySize.y);
    std::vector<float> screen(size_t(width * height * 3));
    for (int n = 0; n < data->CmdListsCount; ++n) {
        const auto &list = *data->CmdLists[n];
        for (const auto &cmd : list.CmdBuffer) {
            const auto &texture = *static_cast<const Texture *>(cmd.TextureId);
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                const ImDrawVert *v[3];
                for (unsigned k = 0; k < 3; ++k) v[k] = &list.VtxBuffer[int(cmd.VtxOffset + list.IdxBuffer[int(cmd.IdxOffset + i + k)])];
                const auto &a = v[0]->pos, &b = v[1]->pos, &c = v[2]->pos;
                const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
                if (area == 0) continue;
                const int x0 = std::max({0, int(cmd.ClipRect.x), int(std::min({a.x, b.x, c.x}))}),
                          x1 = std::min({width, int(cmd.ClipRect.z), int(std::max({a.x, b.x, c.x})) + 1}),
                          y0 = std::max({0, int(cmd.ClipRect.y), int(std::min({a.y, b.y, c.y}))}),
                          y1 = std::min({height, int(cmd.ClipRect.w), int(std::max({a.y, b.y, c.y})) + 1});
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                        const float w1 = ((px - a.x) * (c.y - a.y) - (py - a.y) * (c.x - a.x)) / area,
                                    w2 = ((b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x)) / area, w0 = 1 - w1 - w2;
                        // On an edge, only the top or left triangle draws
                        auto inside = [&](float w, const ImVec2 &p, const ImVec2 &q) {
                            const float dy = (q.y - p.y) * (area > 0 ? 1.0f : -1.0f), dx = (q.x - p.x) * (area > 0 ? 1.0f : -1.0f);
                            return w > 1e-6f || (w > -1e-6f && (dy < 0 || (dy == 0 && dx > 0)));
                        };
                        if (!inside(w0, b, c) || !inside(w1, c, a) || !inside(w2, a, b)) continue;
                        float color[4], sample[4] = {};
                        for (int k = 0; k < 4; ++k)
                            color[k] = (w0 * float(v[0]->col >> (8 * k) & 255) + w1 * float(v[1]->col >> (8 * k) & 255) +
                                        w2 * float(v[2]->col >> (8 * k) & 255)) / 255;
                        const float u = (w0 * v[0]->uv.x + w1 * v[1]->uv.x + w2 * v[2]->uv.x) * float(texture.width) - 0.5f,
                                    t = (w0 * v[0]->uv.y + w1 * v[1]->uv.y + w2 * v[2]->uv.y) * float(texture.height) - 0.5f;
                        const int iu = int(std::floor(u)), it = int(std::floor(t));
                        for (int k = 0; k < 4; ++k) {
                            const int sx = std::clamp(iu + (k & 1), 0, texture.width - 1), sy = std::clamp(it + (k >> 1), 0, texture.height - 1);
                            const float f = ((k & 1) ? u - float(iu) : 1 - u + float(iu)) * ((k >> 1) ? t - float(it) : 1 - t + float(it));
                            for (int ch = 0; ch < 4; ++ch) sample[ch] += f * float(texture.rgba[size_t((sy * texture.width + sx) * 4 + ch)]) / 255;
                        }
                        const float alpha = color[3] * sample[3];
                        for (int k = 0; k < 3; ++k) {
                            auto &out = screen[size_t((y * width + x) * 3 + k)];
                            out = out * (1 - alpha) + color[k] * sample[k] * alpha;
                        }
                    }
            }
        }
    }
    std::vector<uint8_t> bytes(screen.size());
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(std::clamp(screen[i] * 255 + 0.5f, 0.0f, 255.0f));
    if (auto *file = std::fopen(path.c_str(), "wb")) {
        std::fprintf(file, "P6 %d %d 255\n", width, height);
        std::fwrite(bytes.data(), 1, bytes.size(), file);
        std::fclose(file);
    }
}
} // namespace

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    const std::string directory = std::string(argv[2]) + "/";
    const float height = argc > 3 ? float(std::atoi(argv[3])) : 720;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    const auto fontStart = std::chrono::steady_clock::now();
    if (!ui::loadFonts("romfs/ui")) return 1;
    Texture font;
    unsigned char *pixels;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &font.width, &font.height);
    font.rgba.assign(pixels, pixels + font.width * font.height * 4);
    io.Fonts->SetTexID(&font);
    std::printf("fonts: %dx%d in %d ms\n", font.width, font.height,
                int(std::chrono::duration<double>(std::chrono::steady_clock::now() - fontStart).count() * 1000));

    // The home menu's icon
    io.DisplaySize = ImVec2(256, 256);
    io.DeltaTime = 1.0f / 60;
    ImGui::NewFrame();
    ui::begin();
    const float px = 720.0f / 256;
    ui::gradientY(0, 0, 720, 720, IM_COL32(34, 30, 60, 255), ui::color::background);
    ui::logo(128 * px, 128 * px, 84 * px, 1);
    ImGui::Render();
    save(directory + "icon.ppm");

    const auto config = parseConfig("{\"serverApi\":\"backend\",\"preferredSubtitleLanguage\":\"vie\",\"serverBaseUrl\":\"" + std::string(argv[1]) + "\"}").config;
    CurlHttpClient http;
    HlsProxy proxy(config, http);
    BackendMediaProvider provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });
    Textures textures;
    ImageCache images([&](const std::string &url, const CancelFlag &cancel) { return provider.getImage(url, cancel); }, textures);
    PlayerOptions options;
    options.audioLanguage = "eng";
    options.subtitleLanguage = "vie";
    options.configDir = "romfs/mpv";
    options.singleSegment = true;
    options.videoOutput = options.audioOutput = "null";
    options.hardwareDecoder = "no";
    MpvPlayer player(options);
    int screen = 720;
    App app(provider, player, App::Hooks{[] { return "ky uc"; }, [&] { return screen; }, {}}, {}, argc > 4 ? nullptr : &images); // "plain": without pictures

    App *shown = &app;
    io.DisplaySize = ImVec2(height * 16 / 9, height);
    int number = 0, commands = 0, vertices = 0;
    double slowest = 0;
    auto last = std::chrono::steady_clock::now();
    auto frame = [&](unsigned pressed = 0, unsigned held = 0) {
        const auto now = std::chrono::steady_clock::now();
        io.DeltaTime = std::max(std::chrono::duration<float>(now - last).count(), 0.001f);
        last = now;
        ImGui::NewFrame();
        shown->frame(pressed, held | pressed);
        ImGui::Render();
        slowest = std::max(slowest, std::chrono::duration<double>(std::chrono::steady_clock::now() - now).count());
        int count = 0;
        for (int i = 0; i < ImGui::GetDrawData()->CmdListsCount; ++i) count += ImGui::GetDrawData()->CmdLists[i]->CmdBuffer.Size;
        commands = std::max(commands, count);
        vertices = std::max(vertices, ImGui::GetDrawData()->TotalVtxCount);
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    };
    auto wait = [&](double seconds) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        while (std::chrono::steady_clock::now() < end) frame();
    };
    auto shot = [&](const char *name) {
        char file[64];
        std::snprintf(file, sizeof file, "%02d-%s.ppm", ++number, name);
        save(directory + file);
        last = std::chrono::steady_clock::now(); // saving is slow; the UI should not notice
    };
    auto press = [&](unsigned button, int times = 1, double after = 0.12) {
        for (int i = 0; i < times; ++i) {
            frame(button);
            wait(after);
        }
    };

    for (const char *name : {"splash-a", "splash-b", "splash-c"}) {
        wait(0.3);
        shot(name);
    }
    wait(0.9);
    shot("splash-d");
    wait(5);
    shot("home");
    press(ButtonRight, 9);
    wait(1);
    shot("home-right");
    press(ButtonDown);
    wait(1.2);
    shot("home-row2");
    press(ButtonDown, 5, 1);
    wait(1);
    shot("home-genre-rows");
    press(ButtonR);
    wait(2.5);
    shot("movies");
    press(ButtonDown, 4);
    press(ButtonRight, 2);
    wait(2.5);
    shot("movies-down");
    press(ButtonR, 2);
    wait(0.5);
    press(ButtonDown);
    press(ButtonRight);
    wait(0.5);
    shot("genres");
    press(ButtonA);
    wait(2.5);
    shot("genre");
    press(ButtonY);
    wait(0.3);
    shot("search-empty");
    for (const char c : std::string("ky")) { // from wherever the focus is: go to "a" first
        press(ButtonUp, 7, 0.02);
        press(ButtonLeft, 6, 0.02);
        press(ButtonDown, (c - 'a') / 6, 0.02);
        press(ButtonRight, (c - 'a') % 6, 0.02);
        press(ButtonA);
    }
    wait(2);
    shot("search");
    press(ButtonRight, 6);
    wait(1);
    shot("search-suggestion");
    press(ButtonY); // the system keyboard
    wait(2.5);
    shot("results");
    press(ButtonL); // series
    wait(2.5);
    press(ButtonRight, 2);
    press(ButtonA);
    wait(2);
    shot("details");
    press(ButtonDown, 1);
    wait(0.8);
    shot("details-down");
    press(ButtonRight, 2);
    wait(0.8);
    shot("details-episode");
    press(ButtonDown, 3);
    wait(1.5);
    shot("details-related");
    press(ButtonUp, 5);
    press(ButtonA);
    wait(0.8);
    shot("opening");
    for (int i = 0; i < 100 && app.playback() != PlaybackSession::State::Playing; ++i) wait(0.1);
    wait(3);
    press(ButtonA);
    wait(1);
    shot("paused");
    press(ButtonRight, 3, 0.05);
    shot("seeking");
    wait(3);
    press(ButtonX);
    press(ButtonDown);
    wait(0.5);
    shot("options");
    // The dock, then 720p on the TV, then 1080p again
    press(ButtonDown, 12);
    shot("options-handheld");
    auto until = [&](int height) {
        for (int i = 0; i < 100 && (app.playback() != PlaybackSession::State::Playing || player.status().height != height); ++i) wait(0.1);
        wait(1);
        std::printf("wanted %dp, playing %dp at %.0f s\n", height, player.status().height, player.status().position);
    };
    screen = 1080;
    until(1080);
    press(ButtonDown, 12);
    press(ButtonA);
    until(720);
    shot("options-docked");
    press(ButtonUp);
    press(ButtonA);
    until(1080);
    press(ButtonX);
    press(ButtonB); // stop; the place is kept
    wait(1.5);
    shot("resume");
    press(ButtonDown);
    wait(1);
    shot("resume-episode");
    std::printf("pictures loaded %d, most draw commands %d, vertices %d, slowest frame %.1f ms\n", textures.puts, commands,
                vertices, slowest * 1000);
    // Half a series and a few films watched, and some titles kept for later
    {
        History history;
        MyList list;
        const CancelFlag go{false};
        const auto home = provider.getHome(go);
        std::string series;
        for (const auto &section : home.sections)
            for (size_t i = 0; i < section.items.size() && i < 4; ++i) {
                const auto details = provider.getTitle(section.items[i].id, go);
                const auto &id = details.summary.id;
                if (i % 2 && !list.has(id)) list.toggle(details.summary);
                if (details.episodes.size() > 2) history.watched(series = id, {details.episodes[1].id, 500.0 + 300 * double(i), 2400}, "");
                else if (details.episodes.empty()) history.watched(id, {"", 1000.0 + 900 * double(i), 6000}, "");
                history.describe(details);
            }
        const auto details = provider.getTitle(series, go);
        history.watched(series, {details.episodes[1].id, 20, 2400}, "");
        Settings chosen;
        chosen.subtitleLanguage = "vie";
        App other(provider, player, App::Hooks{[] { return ""; }, [&] { return screen; }, {}}, chosen, &images, history, list);
        shown = &other;
        wait(5);
        shot("own-rows");
        press(ButtonX);
        shot("menu");
        press(ButtonB);
        press(ButtonDown);
        wait(1);
        shot("my-list");
        press(ButtonUp);
        press(ButtonA);
        for (int i = 0; i < 100 && other.playback() != PlaybackSession::State::Playing; ++i) wait(0.1);
        wait(2);
        press(ButtonDown);
        wait(2);
        shot("episodes-on-film");
        press(ButtonB);
        frame(ButtonR);
        const auto &status = player.status();
        for (int i = 0; i < 900 && status.position < status.duration - 30; ++i) {
            frame(0, i % 90 < 80 ? 0u + ButtonR : 0u);
        }
        wait(2);
        press(ButtonLeft);
        for (int i = 0; i < 100; ++i) frame();
        std::printf("near the end: %.0f of %.0f s\n", status.position, status.duration);
        shot("credits");
        for (int i = 0; i < 400 && other.playback() != PlaybackSession::State::Idle; ++i) wait(0.1);
        wait(2.5);
        shot("up-next");
        press(ButtonB);
        press(ButtonRight);
        wait(1);
        shot("details-list"); // the title's page
    }
    // Updating, and what is new afterwards
    for (const bool news : {false, true}) {
        App::Hooks hooks{[] { return ""; }, [&] { return screen; }, {}};
        if (news) {
            hooks.version = "1.0.0";
            hooks.checkUpdate = [](const CancelFlag &) { return std::optional<Release>(); };
            hooks.news = UpdateRecord{"1.1.0", plainNotes("### Added\n- **Tự cập nhật** từ GitHub, rồi mở lại app.\n- A film with dozens of audio "
                                      "tracks opens at once, since only the chosen one is loaded and the others wait until you ask for them.\n\n"
                                      "### Fixed\n- Crash when starting again after `+`\n- one\n- two\n- three\n- four\n- five\n- six\n- seven")};
        } else {
            hooks.checkUpdate = [](const CancelFlag &) { return Release{"1.1.0", "", "", "", 1}; };
            hooks.downloadUpdate = [](const Release &, std::atomic_int &percent, const CancelFlag &cancel) {
                for (percent = 45; !cancel;) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            };
        }
        Settings chosen;
        chosen.audioLanguage = "eng";
        chosen.subtitleLanguage = "vie";
        App other(provider, player, hooks, chosen, &images);
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(12);
        while (std::chrono::steady_clock::now() < end) {
            io.DeltaTime = 0.012f;
            ImGui::NewFrame();
            other.frame(0, 0);
            ImGui::Render();
            std::this_thread::sleep_for(std::chrono::milliseconds(12));
        }
        shot(news ? "news" : "updating");
        if (!news) continue;
        for (const unsigned button : {0u + ButtonA, 0u + ButtonMinus, 0u, 0u + ButtonDown, 0u + ButtonDown, 0u}) {
            io.DeltaTime = 0.1f;
            ImGui::NewFrame();
            other.frame(button, button);
            ImGui::Render();
        }
        shot("settings");
    }
}
