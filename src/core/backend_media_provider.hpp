// Speaks the "backend" API in README.md: slugs, titles per language, sources
// under /api/watch, and subtitles as HLS renditions.
#pragma once
#include <functional>
#include <map>
#include <mutex>

#include <nlohmann/json.hpp>

#include "hls.hpp"
#include "provider.hpp"
#include "server_client.hpp"

namespace pp {

struct StreamRequest {
    Url url;
    // For the main playlist only: files already fetched, by path. The playlist
    // itself may have been reduced to what the player should open.
    std::map<std::string, std::string> files;
    // The URL is the playlist of a subtitle; the player wants the file it names.
    bool subtitle = false;
};

class BackendMediaProvider : public IMediaProvider {
public:
    // Turns an address on the server into the one the player should open.
    using Route = std::function<std::string(const StreamRequest &)>;

    BackendMediaProvider(const Config &config, IHttpClient &http, Route route)
        : server_(config, http), route_(std::move(route)), audioLanguage_(config.preferredAudioLanguage),
          titleLanguage_(config.preferredSubtitleLanguage) {}

    void setLanguages(const std::string &audio, const std::string &titles) override {
        std::lock_guard<std::mutex> lock(mutex_);
        audioLanguage_ = audio;
        titleLanguage_ = titles;
    }

    HomePage getHome(const CancelFlag &cancel) override;
    std::vector<MediaSummary> search(const std::string &query, const CancelFlag &cancel) override;
    bool hasCatalog() const override { return true; }
    CatalogPage browse(const CatalogQuery &query, const CancelFlag &cancel) override;
    std::vector<Genre> getGenres(const CancelFlag &cancel) override;
    std::vector<MediaSummary> genreTitles(const std::string &genre, const CancelFlag &cancel) override;
    std::vector<MediaSummary> suggest(const std::string &text, const CancelFlag &cancel) override;
    std::string getImage(const std::string &url, const CancelFlag &cancel) override;
    MediaDetails getTitle(const std::string &id, const CancelFlag &cancel) override;
    PlaybackSource getPlayback(const std::string &id, const std::string &episodeId, int maxHeight,
                               const CancelFlag &cancel, const AudioTrackInfo &audio = {}) override;

private:
    Episode episodeFrom(const nlohmann::json &item) const;
    MediaSummary summaryFrom(const nlohmann::json &item) const;
    std::vector<MediaSummary> summariesFrom(const nlohmann::json &items) const;
    std::vector<MediaSummary> extrasFrom(const nlohmann::json &reply, const char *key) const;
    std::string imageUrl(const std::string &reference) const;
    void openStream(const Url &stream, int maxHeight, const AudioTrackInfo &audio, const CancelFlag &cancel,
                    PlaybackSource &out);
    void addOpeningFiles(std::vector<Url> &out, const Url &base, const HlsPlaylist &media, bool audio) const;

    std::string audioLanguage() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return audioLanguage_;
    }
    std::string titleLanguage() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return titleLanguage_;
    }

    ServerClient server_;
    Route route_;
    mutable std::mutex mutex_; // for the two below: calls run on other threads
    std::string audioLanguage_, titleLanguage_;
};

} // namespace pp
