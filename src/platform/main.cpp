// Startup sequence derived from NXMP's source/main.cpp
// (https://github.com/proconsule/nxmp), copyright proconsule and darkxex,
// itself based on https://github.com/averne/SwitchWave.
// SPDX-License-Identifier: GPL-3.0-only
#include <curl/curl.h>
#include <imgui.h>
#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>

#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "../core/backend_media_provider.hpp"
#include "../core/config.hpp"
#include "../core/http_media_provider.hpp"
#include "app.hpp"
#include "curl_http_client.hpp"
#include "crash_report.hpp"
#include "hls_proxy.hpp"
#include "imgui_nx.h"
#include "network_guard.hpp"
#include "renderer.hpp"
#include "thread_detach.hpp"

extern "C" u32 __nx_nv_service_type, __nx_nv_transfermem_size;

namespace {

constexpr const char *configPath = "/switch/nxflix/config.json";
constexpr const char *settingsPath = "/switch/nxflix/settings.json";
constexpr const char *historyPath = "/switch/nxflix/history.json";
constexpr const char *listPath = "/switch/nxflix/mylist.json";
constexpr const char *updatePath = "/switch/nxflix/update.json"; // until its notes have been read
constexpr const char *releaseApi = "https://api.github.com/repos/LiusDev/nxflix/releases/latest";
constexpr const char *version = NXFLIX_VERSION; // 0.0.0 = not a release, so never updated
constexpr const char *logPath = "/switch/nxflix/log.txt"; // this run only
constexpr const char *oldLogPath = "/switch/nxflix/log.prev.txt"; // the run before

// The app used to be called Personal Player. Takes over its files once.
void adoptOldFiles() {
    mkdir("/switch/nxflix", 0777);
    for (const char *name : {"config.json", "settings.json"}) {
        const auto to = std::string("/switch/nxflix/") + name;
        if (access(to.c_str(), F_OK) == 0) continue;
        std::FILE *in = std::fopen((std::string("/switch/personal-player/") + name).c_str(), "rb");
        if (!in) continue;
        char data[64 * 1024];
        const size_t size = std::fread(data, 1, sizeof data, in);
        std::fclose(in);
        if (std::FILE *out = std::fopen(to.c_str(), "wb")) {
            std::fwrite(data, 1, size, out);
            std::fclose(out);
        }
    }
}

// Closing waits for the network, the player and the GPU. If one of them never
// finishes, the console would be stuck on the last picture: end the process.
class ExitGuard {
public:
    void start() {
        if (started_) return;
        ueventCreate(&finished_, false);
        // Above the main thread's priority, so nothing it does can hold this up.
        if (R_FAILED(threadCreate(&thread_, watch, this, nullptr, 0x8000, 0x20, -2))) return;
        started_ = R_SUCCEEDED(threadStart(&thread_));
        if (!started_) threadClose(&thread_);
    }
    ~ExitGuard() { stop(); }
    void stop() {
        if (!std::exchange(started_, false)) return;
        ueventSignal(&finished_);
        threadWaitForExit(&thread_);
        threadClose(&thread_);
    }

private:
    static void watch(void *self) {
        if (R_SUCCEEDED(waitSingle(waiterForUEvent(&static_cast<ExitGuard *>(self)->finished_), 4'000'000'000))) return;
        pp::crashStage("exit: stuck, process ended");
        svcExitProcess();
    }

    UEvent finished_{};
    Thread thread_{};
    bool started_ = false;
};

// Writing to the SD card can take longer than a frame, and the place in a film is
// saved while it plays, so another thread does it.
class Writer {
public:
    Writer() : thread_([this] { work(); }) {}
    ~Writer() { // writes what is left
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }
    void write(const pp::History &history) {
        {
            std::lock_guard lock(mutex_);
            history_ = history;
        }
        wake_.notify_one();
    }
    void write(const pp::MyList &list) {
        {
            std::lock_guard lock(mutex_);
            list_ = list;
        }
        wake_.notify_one();
    }

private:
    void work() {
        std::unique_lock lock(mutex_);
        while (true) {
            wake_.wait(lock, [&] { return stop_ || history_ || list_; });
            if (!history_ && !list_) return;
            const auto history = std::exchange(history_, std::nullopt);
            const auto list = std::exchange(list_, std::nullopt);
            lock.unlock();
            if (history && !history->save(historyPath)) std::fprintf(stderr, "cannot write %s\n", historyPath);
            if (list && !list->save(listPath)) std::fprintf(stderr, "cannot write %s\n", listPath);
            lock.lock();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<pp::History> history_;
    std::optional<pp::MyList> list_;
    bool stop_ = false;
    std::thread thread_; // last: it uses the others
};

unsigned translate(u64 down) {
    constexpr struct {
        u64 from;
        unsigned to;
    } map[] = {
        {HidNpadButton_A, pp::ButtonA},          {HidNpadButton_B, pp::ButtonB},
        {HidNpadButton_X, pp::ButtonX},          {HidNpadButton_Y, pp::ButtonY},
        {HidNpadButton_L, pp::ButtonL},          {HidNpadButton_R, pp::ButtonR},
        {HidNpadButton_AnyLeft, pp::ButtonLeft}, {HidNpadButton_AnyRight, pp::ButtonRight},
        {HidNpadButton_Plus, pp::ButtonPlus},    {HidNpadButton_AnyUp, pp::ButtonUp},
        {HidNpadButton_AnyDown, pp::ButtonDown}, {HidNpadButton_Minus, pp::ButtonMinus},
    };
    unsigned out = 0;
    for (const auto &m : map)
        if (down & m.from) out |= m.to;
    return out;
}

std::string askSearchText() {
    SwkbdConfig keyboard;
    if (R_FAILED(swkbdCreate(&keyboard, 0))) return {};
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetHeaderText(&keyboard, "Search titles");
    swkbdConfigSetGuideText(&keyboard, "Title, accents not needed");
    swkbdConfigSetStringLenMin(&keyboard, 2); // servers ignore less
    swkbdConfigSetStringLenMax(&keyboard, 64);
    char text[64 * 4 + 1] = {};
    const Result rc = swkbdShow(&keyboard, text, sizeof text);
    swkbdClose(&keyboard);
    return R_SUCCEEDED(rc) ? text : "";
}

void showConfigErrors(pp::Renderer &renderer, const std::vector<std::string> &errors) {
    while (appletMainLoop()) {
        renderer.updateSize();
        renderer.begin();
        const u64 down = imgui::nx::newFrame(renderer.width(), renderer.height());
        ImGui::NewFrame();
        pp::drawConfigErrors(configPath, errors);
        ImGui::Render();
        renderer.present(false);
        if (down & HidNpadButton_Plus) return;
    }
}

// Where this app is on the SD card; "" if it was started in some other way.
std::string ownPath(int argc, char **argv) {
    const std::string path = argc > 0 && argv[0] ? argv[0] : "";
    const bool usable = path.rfind("sdmc:/", 0) == 0 && path.size() > 10 && path.compare(path.size() - 4, 4, ".nro") == 0;
    return usable ? path : "";
}

void addUpdates(pp::App::Hooks &hooks, pp::CurlHttpClient &github, const std::string &appPath) {
    hooks.version = version;
    auto record = pp::loadUpdateRecord(updatePath);
    std::string failed; // was to be installed, but this is still the old version
    if (record && record->version == version) {
        hooks.news = std::move(record);
        hooks.newsSeen = [] { std::remove(updatePath); };
    } else if (record) {
        failed = record->version;
        std::remove(updatePath); // so the next start tries again
        std::fprintf(stderr, "update: %s was not installed\n", failed.c_str());
    }
    if (appPath.empty() || !std::strcmp(version, "0.0.0")) return;
    hooks.checkUpdate = [&github, failed](const pp::CancelFlag &cancel) -> std::optional<pp::Release> {
        const auto reply = github.get(releaseApi, {{"Accept", "application/vnd.github+json"}}, cancel);
        if (reply.status == 404) return std::nullopt; // no release yet
        if (reply.status != 200) throw pp::ProviderError("GitHub answered HTTP " + std::to_string(reply.status) + ".");
        auto release = pp::releaseFrom(reply.body, version);
        if (release && release->version == failed) release.reset(); // no endless restarts
        return release;
    };
    hooks.downloadUpdate = [&github, appPath](const pp::Release &release, std::atomic_int &percent, const pp::CancelFlag &cancel) {
        pp::downloadRelease(github, release, appPath + ".new", percent, cancel);
        pp::saveUpdateRecord(updatePath, {release.version, release.notes});
    };
}

// Returns true if an update has been downloaded.
bool runApp(pp::Renderer &renderer, pp::Config config, bool fullMemory, ExitGuard &exitGuard, const std::string &appPath) {
    pp::allowOnlyServer(config.server); // before anything can open a connection
    pp::Settings defaults;
    defaults.audioLanguage = config.preferredAudioLanguage;
    defaults.subtitleLanguage = config.preferredSubtitleLanguage;
    defaults.autoUpdate = config.autoUpdate;
    const auto settings = pp::loadSettings(settingsPath, defaults);
    config.preferredAudioLanguage = settings.audioLanguage;
    config.preferredSubtitleLanguage = settings.subtitleLanguage;
    const pp::ShutdownStep httpClosed{"exit: http closed"};
    pp::CurlHttpClient http, github{true};
    bool updateReady = false;
    const pp::ShutdownStep proxyClosed{"exit: proxy closed"};
    std::unique_ptr<pp::HlsProxy> proxy; // outlives the player that reads from it
    std::unique_ptr<pp::IMediaProvider> provider;
    if (config.api == pp::ServerApi::Backend) {
        proxy = std::make_unique<pp::HlsProxy>(config, http);
        provider = std::make_unique<pp::BackendMediaProvider>(
            config, http, [&](const pp::StreamRequest &request) { return proxy->route(request); });
    } else {
        provider = std::make_unique<pp::HttpMediaProvider>(config, http);
    }

    const pp::ShutdownStep imagesClosed{"exit: pictures closed"};
    pp::ImageCache images(
        [&](const std::string &url, const pp::CancelFlag &cancel) { return provider->getImage(url, cancel); }, renderer);

    pp::PlayerOptions options;
    options.audioLanguage = config.preferredAudioLanguage;
    options.subtitleLanguage = config.preferredSubtitleLanguage;
    options.configDir = "romfs:/mpv";
    options.singleSegment = config.api == pp::ServerApi::Backend;
    options.cacheMegabytes = fullMemory ? 192 : 64;
    options.shaderCacheDir = "/switch/nxflix/cache";
    const pp::ShutdownStep playerClosed{"exit: player closed"};
    pp::MpvPlayer player(options);
    player.setLanguages(settings.audioLanguage, settings.subtitleLanguage, settings.subtitles);
    renderer.attachPlayer(player.handle());
    const pp::ShutdownStep videoClosed{"exit: video closed"};
    // Runs before `player` is destroyed, even if something below throws.
    const std::unique_ptr<pp::Renderer, void (*)(pp::Renderer *)> detach(
        &renderer, [](pp::Renderer *r) { r->detachPlayer(); });
    {
        const pp::ShutdownStep appClosed{"exit: app closed"};
        Writer writer; // outlives the app, which saves as it closes
        pp::App::Hooks hooks{askSearchText, [&] {
                         return renderer.height() == 1080 ? config.maxHeightDocked : config.maxHeightHandheld;
                     },
                     [&](const pp::Settings &chosen) {
                         if (!pp::saveSettings(settingsPath, chosen, defaults))
                             std::fprintf(stderr, "cannot write %s\n", settingsPath);
                     },
                     [&](const pp::History &history) {
                         writer.write(history);
                     }};
        hooks.refused = [&] { return proxy && proxy->refused(); };
        hooks.saveList = [&](const pp::MyList &list) { writer.write(list); };
        addUpdates(hooks, github, appPath);
        pp::App app(*provider, player, std::move(hooks),
                    settings, &images, pp::History::load(historyPath), pp::MyList::load(listPath));
        bool keepAwake = false;
        while (appletMainLoop() && !app.exitRequested()) {
            renderer.updateSize();
            renderer.begin();
            const u64 down = imgui::nx::newFrame(renderer.width(), renderer.height());
            ImGui::NewFrame();
            app.frame(translate(down), translate(imgui::nx::heldButtons()), imgui::nx::touch());
            ImGui::Render();

            const bool playing = app.playback() == pp::PlaybackSession::State::Playing;
            if (!playing) renderer.forgetVideo();
            renderer.present(playing);

            const bool awake = app.keepAwake();
            if (awake != keepAwake) appletSetMediaPlaybackState(keepAwake = awake);
        }
        pp::crashStage("exit: asked");
        exitGuard.start();
        updateReady = app.updateReady();
        appletSetMediaPlaybackState(false);
    } // stops playback and joins the network threads
    return updateReady;
}

} // namespace

int main(int argc, char **argv) {
    const auto appPath = ownPath(argc, argv);
    bool updateReady = false;
    appletLockExit(); // HOME > Close ends appletMainLoop() instead of killing us
    adoptOldFiles();
    pp::installCrashReporting();
    std::remove(oldLogPath);
    std::rename(logPath, oldLogPath);
    if (std::freopen(logPath, "w", stderr)) {
        std::setvbuf(stderr, nullptr, _IONBF, 0);
        std::fprintf(stderr, "NXFlix %s diagnostic log\n", version);
    }
    ExitGuard exitGuard; // destroyed last, as main() returns
    const auto type = appletGetAppletType();
    const bool fullMemory = type == AppletType_Application || type == AppletType_SystemApplication;
    std::fprintf(stderr, "startup: applet type %d, full memory %s\n", int(type), fullMemory ? "yes" : "no");
    __nx_nv_service_type = NvServiceType_Factory; // access to the video decoder
    __nx_nv_transfermem_size = (fullMemory ? 16 : 3) * 0x100000;

    auto sockets = *socketGetDefaultInitConfig();
    sockets.bsd_service_type = BsdServiceType_Auto;
    // Each blocking socket call holds a session, and all sockets share one block
    // of memory whose size is sb_efficiency times the sum of the largest buffers.
    // The defaults (3 sessions, 2 MB) are too small for FFmpeg, libcurl and the
    // stream proxy together: new connections fail with ENOBUFS. The UDP size is
    // here only to enlarge that block. The album applet cannot spare the memory.
    if (fullMemory) {
        sockets.num_bsd_sessions = 12;
        sockets.sb_efficiency = 8;
        sockets.udp_rx_buf_size = 0x40000;
    }
    const Result romfs = romfsInit();
    Result network = socketInitialize(&sockets);
    if (R_FAILED(network)) {
        std::fprintf(stderr, "startup: sockets 0x%x, trying the defaults\n", network);
        network = socketInitializeDefault();
    }
    std::fprintf(stderr, "startup: romfs 0x%x, sockets 0x%x\n", romfs, network);
    const bool ready = R_SUCCEEDED(romfs) && R_SUCCEEDED(network);
    if (ready) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        const auto loaded = pp::loadConfig(configPath);

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        auto &io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        // A faster CPU for the fonts, but a slow GPU, so only until there is something to draw.
        appletSetCpuBoostMode(ApmCpuBoostMode_FastLoad);
        const bool fonts = imgui::nx::init();
        appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
        if (fonts) {
            try {
                const pp::ShutdownStep rendererClosed{"exit: renderer closed"};
                pp::Renderer renderer(fullMemory);
                if (loaded.ok())
                    updateReady = runApp(renderer, loaded.config, fullMemory, exitGuard, appPath);
                else
                    showConfigErrors(renderer, loaded.errors);
            } catch (const std::exception &e) {
                std::fprintf(stderr, "fatal: %s\n", e.what());
            }
        }
        pp::joinDetachedThreads();
        ImGui::DestroyContext();
        curl_global_cleanup();
        socketExit();
        pp::crashStage("exit: network closed");
    }
    romfsExit();
    exitGuard.stop(); // its stack would count as locked memory
    pp::reportLockedMemory();
    if (updateReady) { // only now is the .nro closed: romfs is a part of it
        const bool installed = pp::installUpdate(appPath + ".new", appPath);
        std::fprintf(stderr, "update: %s\n", installed ? "installed" : "cannot replace the app");
        // Also with memory still locked: starting the app by hand would be no safer.
        if (installed && envHasNextLoad()) {
            const bool spaces = appPath.find(' ') != std::string::npos;
            const Result next = envSetNextLoad(appPath.c_str(), (spaces ? "\"" + appPath + "\"" : appPath).c_str());
            std::fprintf(stderr, "update: start again 0x%x\n", next);
        } else if (installed) {
            std::fprintf(stderr, "update: this loader cannot start the app again\n");
        }
    }
    appletUnlockExit();
    return 0;
}
