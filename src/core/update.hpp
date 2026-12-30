// Finding, fetching and installing a newer release from GitHub.
#pragma once
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>

#include "http_client.hpp"

namespace pp {

struct Release {
    std::string version; // "1.2.3"
    std::string notes;   // plain text
    std::string url, sha256;
    uint64_t size = 0;
};

// True if both are X.Y.Z and `a` is the later one.
bool newerVersion(const std::string &a, const std::string &b);

// GitHub's release notes without most of their Markdown.
std::string plainNotes(const std::string &markdown);

// Reads GitHub's reply about the latest release. Nothing unless it is newer than
// `current` and has an nxflix.nro whose SHA-256 is stated. Throws ProviderError
// if the reply is malformed.
std::optional<Release> releaseFrom(const std::string &json, const std::string &current);

// Writes the release to `path`, or throws ProviderError and leaves nothing
// there. `http` must follow redirects. `percent` is for show.
void downloadRelease(IHttpClient &http, const Release &release, const std::string &path,
                     std::atomic_int &percent, const CancelFlag &cancel);

// Puts `fresh` in the place of `app` and keeps the old one as `app`.bak. If that
// fails, the old one stays. No one may have `app` open.
bool installUpdate(const std::string &fresh, const std::string &app);

// Left for the next start: what was installed, and what is new in it.
struct UpdateRecord {
    std::string version, notes;
};
std::optional<UpdateRecord> loadUpdateRecord(const std::string &path);
bool saveUpdateRecord(const std::string &path, const UpdateRecord &record);

class Sha256 {
public:
    void add(const void *data, size_t size);
    std::string hex(); // call once, at the end

private:
    void block(const uint8_t *data);
    uint32_t state_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buffer_[64];
    uint64_t total_ = 0;
};

} // namespace pp
