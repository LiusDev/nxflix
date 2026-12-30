#pragma once
#include <atomic>
#include <stdexcept>
#include <string>
#include <vector>

#include "models.hpp"

namespace pp {

// what() is always fit to show to the user.
struct ProviderError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// The server answered, but not with 200. Asking again will not help.
struct StatusError : ProviderError {
    using ProviderError::ProviderError;
};

// The server answers with a picture where the video should be.
struct RefusedError : ProviderError {
    RefusedError() : ProviderError("The server did not give permission to play this video.") {}
};

using CancelFlag = std::atomic_bool;

// Calls block, so run them off the UI thread. They throw ProviderError, and
// return early (also by throwing) once `cancel` becomes true.
class IMediaProvider {
public:
    virtual ~IMediaProvider() = default;
    virtual HomePage getHome(const CancelFlag &cancel) = 0;
    virtual std::vector<MediaSummary> search(const std::string &query, const CancelFlag &cancel) = 0;
    // The languages to prefer from the next call on: for audio, and for titles.
    virtual void setLanguages(const std::string &, const std::string &) {}
    // Servers that can list titles by type and genre; the others only search.
    virtual bool hasCatalog() const { return false; }
    virtual CatalogPage browse(const CatalogQuery &query, const CancelFlag &cancel) {
        return {search(query.text, cancel), false};
    }
    // The rest is optional; empty when the server has no such thing.
    virtual std::vector<Genre> getGenres(const CancelFlag &) { return {}; }
    virtual std::vector<MediaSummary> genreTitles(const std::string &, const CancelFlag &) { return {}; }
    // The bytes of a poster, backdrop or still.
    virtual std::string getImage(const std::string &, const CancelFlag &) {
        throw ProviderError("This server has no pictures.");
    }
    virtual MediaDetails getTitle(const std::string &id, const CancelFlag &cancel) = 0;
    // episodeId is empty for movies. maxHeight is the tallest picture wanted.
    // `audio` is one of PlaybackSource::audio, or empty to choose by language.
    // A title may have several sources; those before `firstSource` are left out.
    virtual PlaybackSource getPlayback(const std::string &id, const std::string &episodeId,
                                       int maxHeight, const CancelFlag &cancel,
                                       const AudioTrackInfo &audio = {}, int firstSource = 0) = 0;
};

} // namespace pp
