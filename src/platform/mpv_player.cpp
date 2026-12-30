// Derived from NXMP; see mpv_player.hpp.
// SPDX-License-Identifier: GPL-3.0-only
#include "mpv_player.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "../core/catalog.hpp"
#include "crash_report.hpp"

namespace pp {
namespace {

// Queues a command; mpv runs them in order. Waiting for the result would freeze
// the interface whenever mpv itself waits for the network.
int command(mpv_handle *mpv, std::vector<const char *> args, uint64_t request = 0) {
    args.push_back(nullptr);
    const int rc = mpv_command_async(mpv, request, args.data());
    if (rc < 0) std::fprintf(stderr, "mpv %s: %s\n", args[0], mpv_error_string(rc));
    return rc;
}

const mpv_node *field(const mpv_node &map, const char *key) {
    if (map.format != MPV_FORMAT_NODE_MAP) return nullptr;
    for (int i = 0; i < map.u.list->num; ++i)
        if (!std::strcmp(map.u.list->keys[i], key)) return &map.u.list->values[i];
    return nullptr;
}
std::string stringField(const mpv_node &map, const char *key) {
    const auto *n = field(map, key);
    return n && n->format == MPV_FORMAT_STRING ? n->u.string : "";
}
int64_t intField(const mpv_node &map, const char *key) {
    const auto *n = field(map, key);
    return n && n->format == MPV_FORMAT_INT64 ? n->u.int64 : 0;
}
bool flagField(const mpv_node &map, const char *key) {
    const auto *n = field(map, key);
    return n && n->format == MPV_FORMAT_FLAG && n->u.flag;
}

} // namespace

MpvPlayer::MpvPlayer(const PlayerOptions &options) : options_(options) {
    mpv_ = mpv_create();
    if (!mpv_) throw std::runtime_error("mpv_create failed");

    const std::string audioLanguages = languageAliases(options.audioLanguage);
    const std::string subtitleLanguages = languageAliases(options.subtitleLanguage);
    const std::string cacheSize = std::to_string(options.cacheMegabytes) + "MiB";
    const std::pair<const char *, const char *> settings[] = {
        {"vo", options.videoOutput.c_str()},
        {"ao", options.audioOutput.c_str()},
        {"hwdec", options.hardwareDecoder.c_str()},
        {"hwdec-codecs", "mpeg1video,mpeg2video,mpeg4,vc1,wmv3,h264,hevc,vp8,vp9,mjpeg"},
        {"alang", audioLanguages.c_str()},
        {"slang", subtitleLanguages.c_str()},
        // The directory holds only the subtitle font; no user mpv.conf is read.
        {"config", "yes"},
        {"config-dir", options.configDir.c_str()},
        {"gpu-shader-cache-dir", options.shaderCacheDir.c_str()},
        {"idle", "yes"},
        // Without this, an HLS file that fails to open is tried as a plain
        // playlist, and the failure is never reported.
        {"demuxer", "lavf"},
        // Load nothing but the URL we were given.
        {"ytdl", "no"},
        {"load-scripts", "no"},
        {"osc", "no"},
        // Built-in scripts, which load-scripts does not cover. Each is a thread.
        {"load-stats-overlay", "no"},
        {"load-osd-console", "no"},
        {"load-auto-profiles", "no"},
        {"input-default-bindings", "no"},
        {"autoload-files", "no"},
        {"resume-playback", "no"},
        {"osd-level", "0"},
        {"reset-on-next-file", "pause"},
        // Network and memory limits.
        {"user-agent", "nxflix/0.1"},
        {"network-timeout", "15"},
        // The proxy restricts remote URLs, so opaque segment names are safe.
        // Desktop FFmpeg otherwise rejects the backend's extensionless paths.
        {"demuxer-lavf-o", options.singleSegment ? "http_multiple=0,extension_picky=0" : "extension_picky=0"},
        {"cache", "yes"},
        {"demuxer-max-bytes", cacheSize.c_str()},
        // Start, or start again after a seek or a gap, with some seconds in
        // hand: one longer wait instead of several short ones.
        {"cache-pause-initial", "yes"},
        {"cache-pause-wait", "6"},
        {"demuxer-max-back-bytes", "16MiB"},
        // Tuning for the Tegra X1: NXMP's, except direct rendering, which
        // wiliwili (the source of this libmpv build) turns off on Switch.
        {"vd-lavc-threads", "4"},
        {"vd-lavc-dr", "no"},
        {"audio-channels", "stereo"},
        {"video-timing-offset", "0"},
        {"interpolation", "no"},
        {"scale", "bilinear"},
        {"dscale", "bilinear"},
        {"cscale", "bilinear"},
        {"correct-downscaling", "no"},
        {"linear-downscaling", "no"},
        {"sigmoid-upscaling", "no"},
        {"hdr-compute-peak", "no"},
        {"dither-depth", "no"},
        {"deband", "no"},
        // For subfont.ttf, Nunito Sans: capitals of 29 lines on a 720-line screen.
        {"sub-font-size", "59"},
        {"sub-border-size", "2.3"},
        {"sub-shadow-offset", "1.5"},
        {"sub-shadow-color", "#A0000000"},
    };
    for (const auto &[name, value] : settings)
        if (const int rc = mpv_set_option_string(mpv_, name, value); rc < 0)
            std::fprintf(stderr, "mpv option %s: %s\n", name, mpv_error_string(rc));

#ifdef __SWITCH__
    mpv_request_log_messages(mpv_, "info");
#else
    mpv_request_log_messages(mpv_, "warn");
#endif
    if (const int rc = mpv_initialize(mpv_); rc < 0) {
        mpv_terminate_destroy(mpv_);
        throw std::runtime_error(std::string("mpv_initialize: ") + mpv_error_string(rc));
    }

    observe();
}

// Observing again makes mpv report every property afresh. Without that, a value
// that is the same in two consecutive files would never be reported.
void MpvPlayer::observe() {
    constexpr uint64_t group = 1;
    status_ = {};
    mpv_unobserve_property(mpv_, group);
    mpv_observe_property(mpv_, group, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, group, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, group, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, group, "paused-for-cache", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, group, "seeking", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, group, "cache-buffering-state", MPV_FORMAT_INT64);
    mpv_observe_property(mpv_, group, "demuxer-cache-time", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, group, "height", MPV_FORMAT_INT64);
    mpv_observe_property(mpv_, group, "video-format", MPV_FORMAT_STRING);
    mpv_observe_property(mpv_, group, "hwdec-current", MPV_FORMAT_STRING);
    mpv_observe_property(mpv_, group, "track-list", MPV_FORMAT_NODE);
}

MpvPlayer::~MpvPlayer() { mpv_terminate_destroy(mpv_); }

long MpvPlayer::load(const PlaybackSource &source) {
    crashStage("mpv loadfile");
    std::fprintf(stderr, "mpv: loadfile %s\n", source.url.c_str());
    started_ = false;
    current_ = 0;
    externalSubtitles_ = source.subtitles;
    separateAudio_ = source.separateAudio;
    resume_ = source.resume;
    wantedSubtitle_.clear();
    oneOfManyAudio_ = !source.audio.empty();

    command(mpv_, {"change-list", "http-header-fields", "clr", ""});
    for (const auto &[name, value] : source.headers)
        command(mpv_, {"change-list", "http-header-fields", "append", (name + ": " + value).c_str()});
    const auto bitrate = source.maxBandwidth > 0 ? std::to_string(source.maxBandwidth) : "max";
    command(mpv_, {"set", "hls-bitrate", bitrate.c_str()});
    command(mpv_, {"set", "start", resume_.position > 0 ? std::to_string(resume_.position).c_str() : "none"});

    // Before the file opens, since a change afterwards downloads audio twice.
    auto languages = languageAliases(options_.audioLanguage);
    if (resume_.audioLike && !resume_.audioLike->language.empty())
        languages = languageAliases(resume_.audioLike->language) + (languages.empty() ? "" : "," + languages);
    command(mpv_, {"set", "alang", languages.c_str()});

    // NXMP and wiliwili both use the asynchronous loadfile command on Switch.
    // In particular, do not request a node result from mpv_command_ret here:
    // the Switch libmpv build crashes in that path before issuing any HTTP
    // request, whereas desktop libmpv accepts it.
    if (command(mpv_, {"loadfile", source.url.c_str()}) < 0) return 0;
    crashStage("mpv loadfile queued");
    return 1; // this player has one active file; poll() maps its events to 1
}

void MpvPlayer::stop() {
    started_ = false;
    current_ = 0;
    externalSubtitles_.clear();
    wantedSubtitle_.clear();
    command(mpv_, {"stop"});
}

std::vector<PlayerEvent> MpvPlayer::poll() {
    std::vector<PlayerEvent> out;
    while (true) {
        const mpv_event *event = mpv_wait_event(mpv_, 0);
        switch (event->event_id) {
        case MPV_EVENT_NONE:
            return out;
        case MPV_EVENT_START_FILE:
            current_ = long(static_cast<mpv_event_start_file *>(event->data)->playlist_entry_id);
            started_ = true;
            status_ = {};
            // Undo the previous title's track choices. Not before now: mpv would
            // apply this to the previous title, which it may still be closing.
            selectAudio(resume_.audio);
            command(mpv_, {"set", "sid", showSubtitles_ ? "auto" : "no"});
            observe();
            break;
        case MPV_EVENT_FILE_LOADED:
            if (started_) {
                chooseTracks();
                if (resume_.paused) command(mpv_, {"set", "pause", "yes"});
                out.push_back({PlayerEvent::Type::Loaded, 1, ""});
            }
            break;
        case MPV_EVENT_END_FILE: {
            const auto *end = static_cast<mpv_event_end_file *>(event->data);
            if (!started_ || end->playlist_entry_id != current_) break;
            started_ = false;
            current_ = 0;
            if (end->reason == MPV_END_FILE_REASON_ERROR || end->reason == MPV_END_FILE_REASON_REDIRECT) {
                std::fprintf(stderr, "mpv: end-file error %d (%s)\n", end->error,
                             mpv_error_string(end->error));
                out.push_back({PlayerEvent::Type::Failed, 1,
                               std::string("Playback failed (") + mpv_error_string(end->error) +
                                   "). Check that the server is running and the file plays elsewhere."});
            } else {
                out.push_back({PlayerEvent::Type::Ended, 1, ""});
            }
            break;
        }
        case MPV_EVENT_COMMAND_REPLY:
            if (event->error < 0 && event->reply_userdata && event->reply_userdata == subtitleRequest_) {
                std::fprintf(stderr, "subtitle not loaded: %s\n", mpv_error_string(event->error));
                wantedSubtitle_.clear();
                refreshTracks();
            }
            break;
        case MPV_EVENT_PROPERTY_CHANGE:
            onProperty(*static_cast<mpv_event_property *>(event->data));
            break;
        case MPV_EVENT_LOG_MESSAGE: {
            const auto *log = static_cast<mpv_event_log_message *>(event->data);
            std::fprintf(stderr, "[mpv/%s] %s", log->prefix, log->text);
            break;
        }
        default:
            break;
        }
    }
}

// Asks mpv directly, because the track-list event may still be queued.
void MpvPlayer::refreshTracks() {
    mpv_node tracks;
    if (mpv_get_property(mpv_, "track-list", MPV_FORMAT_NODE, &tracks) < 0) return;
    readTracks(tracks);
    mpv_free_node_contents(&tracks);
}

// The track that is most like one of another file. Null if there is none.
template <typename Track> static const Track *alike(const std::vector<Track> &tracks, const Track &wanted) {
    const Track *best = nullptr;
    for (const auto &t : tracks) {
        if (t.language == wanted.language && t.title == wanted.title && !(t.language + t.title).empty()) return &t;
        if (!best && (wanted.language.empty() ? t.id == wanted.id && t.language.empty() : sameLanguage(t.language, wanted.language)))
            best = &t;
    }
    return best;
}

void MpvPlayer::chooseTracks() {
    refreshTracks();
    // The choice made at the start of the file may have come too late. And when
    // audio is one of many, mpv may prefer the duplicate inside the video.
    for (const auto &a : status_.audio) {
        const bool wanted = oneOfManyAudio_ ? !a.language.empty() || !a.title.empty() : a.id == resume_.audio;
        if (!wanted) continue;
        if (!a.selected) selectAudio(a.id);
        break;
    }
    if (resume_.audioLike && !resume_.audio && !oneOfManyAudio_)
        if (const auto *a = alike(status_.audio, *resume_.audioLike); a && !a->selected) selectAudio(a->id);
    if (resume_.subtitle >= 0) {
        selectSubtitle(resume_.subtitle);
        return;
    }
    if (const auto &like = resume_.subtitleLike) {
        if (like->id < 0) return selectSubtitle(0);
        if (const auto *s = alike(status_.subtitles, *like)) return selectSubtitle(int(s - status_.subtitles.data()) + 1);
    }
    if (!showSubtitles_) return;
    // mpv has already chosen any embedded track in the preferred language.
    const auto &all = status_.subtitles;
    if (std::any_of(all.begin(), all.end(), [](const SubtitleTrackInfo &s) { return s.selected; })) return;
    for (size_t i = 0; i < all.size(); ++i)
        if (!all[i].id && sameLanguage(options_.subtitleLanguage, all[i].language)) return selectSubtitle(int(i) + 1);
}

void MpvPlayer::onProperty(const mpv_event_property &p) {
    const std::string name = p.name;
    const bool present = p.format != MPV_FORMAT_NONE;
    const double number = p.format == MPV_FORMAT_DOUBLE ? *static_cast<double *>(p.data) : 0;
    const bool flag = p.format == MPV_FORMAT_FLAG && *static_cast<int *>(p.data);
    const std::string text = p.format == MPV_FORMAT_STRING ? *static_cast<char **>(p.data) : "";

    if (name == "time-pos") {
        if (present) status_.position = number; // keep the last value while seeking
    } else if (name == "duration") {
        status_.duration = number;
    } else if (name == "pause") {
        status_.paused = flag;
    } else if (name == "paused-for-cache") {
        status_.buffering = flag;
    } else if (name == "seeking") {
        status_.seeking = flag;
    } else if (name == "cache-buffering-state") {
        status_.bufferPercent = present ? int(*static_cast<int64_t *>(p.data)) : 0;
    } else if (name == "demuxer-cache-time") {
        status_.bufferedUntil = number;
    } else if (name == "height") {
        status_.height = present ? int(*static_cast<int64_t *>(p.data)) : 0;
    } else if (name == "video-format") {
        status_.codec = text;
    } else if (name == "hwdec-current") {
        status_.decoder = text;
    } else if (name == "track-list" && present) {
        readTracks(*static_cast<mpv_node *>(p.data));
    }
}

void MpvPlayer::readTracks(const mpv_node &node) {
    status_.audio.clear();
    status_.subtitles.clear();
    if (node.format != MPV_FORMAT_NODE_ARRAY) return;
    for (int i = 0; i < node.u.list->num; ++i) {
        const auto &track = node.u.list->values[i];
        const auto type = stringField(track, "type");
        const int id = int(intField(track, "id"));
        const auto language = stringField(track, "lang");
        const auto title = stringField(track, "title");
        const bool selected = flagField(track, "selected");
        if (type == "audio" && separateAudio_ && !selected && language.empty() && title.empty())
            continue; // the duplicate inside the video file
        if (type == "audio")
            status_.audio.push_back({id, language, title, selected});
        else if (type == "sub")
            status_.subtitles.push_back(
                {id, language, title, stringField(track, "external-filename"), selected});
    }
    // External ones come after those in the stream, loaded or not.
    auto loaded = std::exchange(status_.subtitles, {});
    for (const auto &s : loaded)
        if (s.url.empty()) status_.subtitles.push_back(s);
    for (auto s : externalSubtitles_) {
        for (const auto &l : loaded)
            if (l.url == s.url) {
                s.id = l.id;
                s.selected = l.selected;
            }
        status_.subtitles.push_back(s);
    }
    if (wantedSubtitle_.empty()) return;
    const auto wanted = std::find_if(status_.subtitles.begin(), status_.subtitles.end(),
                                     [&](const SubtitleTrackInfo &s) { return s.url == wantedSubtitle_; });
    if (wanted != status_.subtitles.end() && wanted->id) { // it has arrived
        if (!wanted->selected) command(mpv_, {"set", "sid", std::to_string(wanted->id).c_str()});
        wantedSubtitle_.clear();
    }
    for (auto s = status_.subtitles.begin(); s != status_.subtitles.end(); ++s) s->selected = s == wanted;
}

void MpvPlayer::togglePause() { command(mpv_, {"cycle", "pause"}); }

void MpvPlayer::seekTo(double seconds) {
    const auto target = std::to_string(seconds);
    // Exact, because key frames can be 20 seconds apart: seeking to one could
    // turn "10 seconds back" into a jump forward, or nearly 30 back.
    command(mpv_, {"seek", target.c_str(), "absolute+exact"});
}

void MpvPlayer::setSubtitlePercent(int percent) {
    command(mpv_, {"set", "sub-scale", std::to_string(percent / 100.0).c_str()});
}

void MpvPlayer::setBoost(int decibels) {
    // Mixed down to stereo first: that adds channels up, and could clip after the limiter.
    const auto filter = "lavfi=[aformat=sample_fmts=fltp:channel_layouts=stereo,volume=" + std::to_string(decibels) +
                        "dB,alimiter=level=0:limit=0.95]";
    command(mpv_, {"set", "af", decibels > 0 ? filter.c_str() : ""});
}

void MpvPlayer::setLanguages(const std::string &audio, const std::string &subtitles, bool showSubtitles) {
    options_.audioLanguage = audio;
    options_.subtitleLanguage = subtitles;
    showSubtitles_ = showSubtitles;
    command(mpv_, {"set", "alang", languageAliases(audio).c_str()});
    command(mpv_, {"set", "slang", languageAliases(subtitles).c_str()});
}

void MpvPlayer::selectAudio(int id) {
    command(mpv_, {"set", "aid", id > 0 ? std::to_string(id).c_str() : "auto"});
    // With everything downloaded, FFmpeg has nothing more to give and mpv would
    // take that for the end of the film. A seek makes it read again.
    if (started_ && status_.duration > 0 && status_.bufferedUntil > status_.duration - 2) seekTo(status_.position);
}

void MpvPlayer::selectSubtitle(int number) {
    auto &all = status_.subtitles;
    if (number > int(all.size())) return;
    const auto chosen = number > 0 ? all[size_t(number) - 1] : SubtitleTrackInfo{};
    if (number > 0 && !chosen.id && chosen.url == wantedSubtitle_) return; // on its way
    wantedSubtitle_.clear();
    if (number <= 0 || chosen.id) {
        command(mpv_, {"set", "sid", number > 0 ? std::to_string(chosen.id).c_str() : "no"});
    } else {
        // readTracks() selects it on arrival, unless another choice came first.
        wantedSubtitle_ = chosen.url;
        command(mpv_, {"sub-add", chosen.url.c_str(), "auto", chosen.title.c_str(), chosen.language.c_str()}, ++subtitleRequest_);
    }
    for (size_t i = 0; i < all.size(); ++i) all[i].selected = int(i) + 1 == number;
}

} // namespace pp
