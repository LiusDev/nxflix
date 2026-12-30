// Speaks the JSON API described in README.md. Nothing outside this class knows
// its paths, field names or authentication header.
#pragma once
#include "provider.hpp"
#include "server_client.hpp"

namespace pp {

class HttpMediaProvider : public IMediaProvider {
public:
    HttpMediaProvider(const Config &config, IHttpClient &http) : server_(config, http) {}

    HomePage getHome(const CancelFlag &cancel) override;
    std::vector<MediaSummary> search(const std::string &query, const CancelFlag &cancel) override;
    MediaDetails getTitle(const std::string &id, const CancelFlag &cancel) override;
    PlaybackSource getPlayback(const std::string &id, const std::string &episodeId, int maxHeight,
                               const CancelFlag &cancel,
                               const AudioTrackInfo &audio = {}, int firstSource = 0) override;

private:
    ServerClient server_;
};

} // namespace pp
