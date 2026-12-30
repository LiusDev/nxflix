// libmpv wrapper. Derived from NXMP's source/libmpv/libmpv.{h,cpp}
// (https://github.com/proconsule/nxmp), copyright proconsule and darkxex.
// SPDX-License-Identifier: GPL-3.0-only
//
// Changes from NXMP: events instead of globals, HTTP headers, HLS variant
// limit, external subtitles; no DVD, equalizer, shader or overclock support.
#pragma once
#include <mpv/client.h>

#include <string>
#include <vector>

#include "../core/playback_session.hpp"

namespace pp {

struct PlayerOptions {
    std::string audioLanguage;
    std::string subtitleLanguage;
    std::string configDir; // holds subfont.ttf, the subtitle font
    std::string shaderCacheDir; // writable; "" = mpv's default
    std::string videoOutput = "libmpv";
    std::string audioOutput = "hos";
    std::string hardwareDecoder = "nvtegra";
    // Fetch one HLS segment at a time. FFmpeg would otherwise fetch the next one
    // too, and the one needed now would get half the bandwidth after a seek.
    bool singleSegment = false;
    int cacheMegabytes = 64; // read ahead, also while paused
};

struct PlayerStatus {
    double position = 0, duration = 0; // seconds
    bool paused = false, buffering = false, seeking = false;
    int bufferPercent = 0;    // while buffering
    double bufferedUntil = 0; // seconds, on the same scale as position
    int height = 0;
    std::string codec;   // "h264", "hevc", ...
    std::string decoder; // "nvtegra", or "no" for software
    std::vector<AudioTrackInfo> audio;
    std::vector<SubtitleTrackInfo> subtitles;
};

// Use from one thread. Destroy any render context before this object.
class MpvPlayer : public IPlayerBackend {
public:
    explicit MpvPlayer(const PlayerOptions &options); // throws std::runtime_error
    ~MpvPlayer() override;
    MpvPlayer(const MpvPlayer &) = delete;
    MpvPlayer &operator=(const MpvPlayer &) = delete;

    long load(const PlaybackSource &source) override;
    void stop() override;

    std::vector<PlayerEvent> poll(); // call every frame; also refreshes status()
    const PlayerStatus &status() const { return status_; }

    void togglePause();
    void seekTo(double seconds);
    void setSubtitlePercent(int percent);
    void setBoost(int decibels); // makes the sound louder, without clipping its peaks
    // For the titles loaded from now on.
    void setLanguages(const std::string &audio, const std::string &subtitles, bool showSubtitles);
    void selectAudio(int id); // 0 = by language
    void selectSubtitle(int number); // in status().subtitles, from 1; 0 = off. Loads the file if needed

    mpv_handle *handle() const { return mpv_; }

private:
    void observe();
    void onProperty(const mpv_event_property &property);
    void readTracks(const mpv_node &node);
    void refreshTracks();
    void chooseTracks();

    mpv_handle *mpv_ = nullptr;
    PlayerOptions options_;
    PlayerStatus status_;
    std::vector<SubtitleTrackInfo> externalSubtitles_;
    bool separateAudio_ = false;
    ResumePoint resume_;
    std::string wantedSubtitle_; // address of the external one being loaded
    uint64_t subtitleRequest_ = 0; // the last one's number, for its reply
    bool showSubtitles_ = true;
    bool oneOfManyAudio_ = false;  // the stream holds one of PlaybackSource::audio
    long current_ = 0; // mpv's id for the active START_FILE, never exposed to the session
    bool started_ = false;
};

} // namespace pp
