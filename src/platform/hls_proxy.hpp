// A loopback HTTP server between mpv and the configured server.
//
// It exists because FFmpeg cannot read segments wrapped in PNG files, and cannot
// seek in long fMP4 segments, which become MPEG-TS here. Paths map one to one,
// so relative playlist entries keep working. Only the configured server is ever
// contacted, and apiKey is added here rather than given to mpv.
//
// Sockets are scarce on the console: all of them share a few megabytes, and
// when that runs out new connections are reset. So connections are kept and
// reused, and their buffers are small.
#pragma once
#include <atomic>
#include <list>
#include <mutex>
#include <string>
#include <thread>

#include "../core/backend_media_provider.hpp"
#include "../core/fmp4_to_ts.hpp"
#include "../core/server_client.hpp"

namespace pp {

class HlsProxy {
public:
    HlsProxy(const Config &config, IHttpClient &http); // throws std::runtime_error
    ~HlsProxy();
    HlsProxy(const HlsProxy &) = delete;
    HlsProxy &operator=(const HlsProxy &) = delete;

    // The local address for a stream, whose URL must be on the server. One with
    // files replaces the stream before it. Throws ProviderError if the proxy
    // cannot be reached, even through a new listening socket.
    std::string route(const StreamRequest &request);
    // Whether the server has answered with a picture in place of a segment of
    // the last stream routed with files. Asking clears it.
    bool refused();
    int accepted() const { return accepted_; } // connections so far

private:
    struct Connection {
        std::thread thread;
        std::atomic_bool done{false};
    };

    int listenOn(int port);
    bool answers() const;
    void ensureReachable();
    void acceptLoop(int listener);
    bool serve(int fd);
    enum class Relay { Sent, CutShort, IsPlaylist, Refused };
    Relay relay(int fd, const Url &url, std::string &playlist);
    std::string rewritePlaylist(const Url &base, const std::string &text);
    std::string convertPlaylist(const Url &base, const std::string &text);
    std::shared_ptr<const Mp4Init> initOf(const Url &segment); // null = pass it on unchanged
    std::string wholeFile(const Url &url, std::string body);
    std::string local(const Url &url) const;

    ServerClient server_;
    std::atomic_int port_{0};
    std::atomic_bool reopen_{false}; // asks the accept thread for another listening socket
    std::atomic_int accepted_{0};
    CancelFlag stop_{false};
    std::mutex mutex_;
    // All guarded by mutex_:
    int routed_ = 0; // streams routed with files so far
    bool denied_ = false;  // the server refuses the last of them: it is not asked again
    bool refused_ = false; // the same, until refused() has told
    StreamRequest current_; // the last stream routed with files
    std::map<std::string, std::shared_ptr<const Mp4Init>> inits_; // of its fMP4 segments, by path
    std::list<Connection> connections_; // accept thread only, then the destructor
    std::thread acceptThread_;
};

} // namespace pp
