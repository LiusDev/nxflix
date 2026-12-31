#include "hls_proxy.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <utility>

#include "../core/hls.hpp"
#include "../core/segment.hpp"

namespace pp {
namespace {

#ifdef MSG_NOSIGNAL
constexpr int sendFlags = MSG_NOSIGNAL;
#else
constexpr int sendFlags = 0;
#endif

// Waits in short steps so that shutdown is quick. False = stop, timeout or error.
bool ready(int fd, short events, const CancelFlag &stop, int seconds) {
    for (int i = 0; i < seconds * 10 && !stop; ++i) {
        pollfd p{fd, events, 0};
        const int n = poll(&p, 1, 100);
        if (n > 0) return true;
        if (n < 0 && errno != EINTR) return false;
    }
    return false;
}

// Bytes on their way to mpv. add() never waits, so a paused player does not
// hold up the transfer from the server: the segment waits here instead.
class Outbox {
public:
    explicit Outbox(int fd) : fd_(fd) {}

    bool add(const std::string &data) { // false = mpv closed the connection
        data_ += data;
        return flush();
    }
    bool chunk(const char *data, size_t size) { // HTTP chunked encoding
        char length[24];
        std::snprintf(length, sizeof length, "%zx\r\n", size);
        data_ += length;
        data_.append(data, size);
        data_ += "\r\n";
        return flush();
    }
    // Waits for as long as mpv keeps the connection open. True = all sent.
    bool drain(const CancelFlag &stop) {
        while (!stop && flush()) {
            if (sent_ == data_.size()) return true;
            ready(fd_, POLLOUT, stop, 1);
        }
        return false;
    }

private:
    bool flush() {
        while (sent_ < data_.size()) {
            const auto n = send(fd_, data_.data() + sent_, std::min<size_t>(data_.size() - sent_, 64 * 1024), sendFlags);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
            if (n <= 0) return false;
            sent_ += size_t(n);
        }
        data_.clear();
        sent_ = 0;
        return true;
    }

    int fd_;
    std::string data_;
    size_t sent_ = 0;
};

void nonBlocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

// Answered by the proxy itself, to show that it can be reached.
constexpr char alivePath[] = "/nxflix-alive";

constexpr size_t maxPlaylist = 16 * 1024 * 1024;

bool isPlaylist(const std::string &body) {
    return body.compare(0, 7, "#EXTM3U") == 0 || body.compare(0, 10, "\xEF\xBB\xBF#EXTM3U") == 0;
}

// "Range: bytes=a-" or "bytes=a-b". False when absent or of another form.
bool parseRange(const std::string &request, size_t &first, size_t &last) {
    std::string lower = request;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : char(c); });
    const auto at = lower.find("\r\nrange: bytes=");
    if (at == std::string::npos) return false;
    const char *p = lower.c_str() + at + 15;
    char *end = nullptr;
    if (*p < '0' || *p > '9') return false;
    first = std::strtoull(p, &end, 10);
    if (*end != '-') return false;
    last = end[1] >= '0' && end[1] <= '9' ? std::strtoull(end + 1, nullptr, 10) : SIZE_MAX;
    return last >= first;
}

} // namespace

HlsProxy::HlsProxy(const Config &config, IHttpClient &http) : server_(config, http) {
    const int fd = listenOn(0);
    sockaddr_in bound{};
    socklen_t size = sizeof bound;
    if (fd >= 0 && getsockname(fd, reinterpret_cast<sockaddr *>(&bound), &size) == 0) port_ = ntohs(bound.sin_port);
    if (!port_) {
        if (fd >= 0) close(fd);
        throw std::runtime_error("The local stream proxy could not start.");
    }
    acceptThread_ = std::thread([this, fd] { acceptLoop(fd); });
}

HlsProxy::~HlsProxy() {
    stop_ = true;
    acceptThread_.join();
    for (auto &c : connections_) c.thread.join();
}

int HlsProxy::listenOn(int port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    // Accepted sockets inherit these.
    int sendBuffer = 64 * 1024, receiveBuffer = 8 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sendBuffer, sizeof sendBuffer);
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &receiveBuffer, sizeof receiveBuffer);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(uint16_t(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // not reachable from the network
    if (bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0 || listen(fd, 16) != 0) {
        close(fd);
        return -1;
    }
    nonBlocking(fd);
    return fd;
}

void HlsProxy::acceptLoop(int listener) {
    while (!stop_) {
        const bool deaf = reopen_;
        if (deaf && listener >= 0) {
            close(listener);
            listener = -1;
        }
        if (listener < 0) {
            // The same port if possible: the stream that plays knows no other.
            if (!deaf) listener = listenOn(port_);
            if (listener < 0) listener = listenOn(0);
            sockaddr_in bound{};
            socklen_t size = sizeof bound;
            if (listener < 0 || getsockname(listener, reinterpret_cast<sockaddr *>(&bound), &size) != 0) {
                std::fprintf(stderr, "proxy: cannot listen: %s, %zu open\n", std::strerror(errno), connections_.size());
                if (listener >= 0) close(listener);
                listener = -1;
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }
            port_ = ntohs(bound.sin_port);
            reopen_ = false;
            std::fprintf(stderr, "proxy: listening again, port %d\n", port_.load());
        }
        for (auto it = connections_.begin(); it != connections_.end();) {
            if (it->done) {
                it->thread.join();
                it = connections_.erase(it);
            } else {
                ++it;
            }
        }
        pollfd p{listener, POLLIN, 0};
        const int n = poll(&p, 1, 100);
        if ((n < 0 && errno != EINTR) || (n > 0 && !(p.revents & POLLIN))) { // the console slept
            close(listener);
            listener = -1;
            continue;
        }
        if (n <= 0) continue;
        const int fd = accept(listener, nullptr, nullptr);
        if (fd < 0) {
            std::fprintf(stderr, "proxy: accept: %s, %zu open\n", std::strerror(errno), connections_.size());
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        ++accepted_;
        nonBlocking(fd);
#ifdef SO_NOSIGPIPE
        int on = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
        auto &connection = connections_.emplace_back();
        connection.thread = std::thread([this, fd, &connection] {
            try {
                while (serve(fd)) {
                }
            } catch (const std::exception &e) {
                std::fprintf(stderr, "proxy: %s\n", e.what());
            }
            close(fd);
            connection.done = true;
        });
    }
    if (listener >= 0) close(listener);
}

// Whether a request gets through, as one from mpv would.
bool HlsProxy::answers() const {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        std::fprintf(stderr, "proxy: no socket: %s\n", std::strerror(errno));
        return false;
    }
    nonBlocking(fd);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(uint16_t(port_));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const auto request = std::string("GET ") + alivePath + " HTTP/1.1\r\n\r\n";
    char reply[16];
    const bool connecting = connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0 || errno == EINPROGRESS;
    const bool ok = connecting && ready(fd, POLLOUT, stop_, 1) &&
                    send(fd, request.data(), request.size(), sendFlags) == ssize_t(request.size()) &&
                    ready(fd, POLLIN, stop_, 1) && recv(fd, reply, sizeof reply, 0) > 0;
    if (!ok) std::fprintf(stderr, "proxy: port %d does not answer: %s\n", port_.load(), std::strerror(errno));
    close(fd);
    return ok;
}

// The listening socket can die without poll() ever saying so. Every stream
// would then fail to open until the app is started again.
void HlsProxy::ensureReachable() {
    if (answers()) return;
    reopen_ = true;
    for (int i = 0; i < 20 && reopen_ && !stop_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (reopen_ || !answers()) throw ProviderError("The app cannot reach its own stream proxy. Close the app and open it again.");
}

// Marks the address of a subtitle's playlist, to be answered with its file.
constexpr char subtitlePrefix[] = "/nxflix-subtitle";

std::string HlsProxy::route(const StreamRequest &request) {
    if (!request.subtitle) ensureReachable();
    std::lock_guard<std::mutex> lock(mutex_);
    if (!request.files.empty()) {
        // The same title at another quality: the old one plays until the new
        // one is ready, so its segments must still be converted.
        if (request.url.path != current_.url.path) inits_.clear();
        current_ = request;
        ++routed_;
        denied_ = refused_ = false;
    }
    if (request.subtitle) return "http://127.0.0.1:" + std::to_string(port_) + subtitlePrefix + request.url.path;
    return local(request.url);
}

bool HlsProxy::refused() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::exchange(refused_, false);
}

std::string HlsProxy::local(const Url &url) const {
    return "http://127.0.0.1:" + std::to_string(port_) + url.path;
}

// Relative entries already lead back here. Full addresses must be changed, or
// FFmpeg would contact them directly.
std::string HlsProxy::rewritePlaylist(const Url &base, const std::string &text) {
    auto rewrite = [&](const std::string &uri) -> std::string {
        if (uri.find("://") == std::string::npos && uri.rfind("//", 0) != 0) return uri;
        try {
            return local(server_.mediaUrl(base, uri));
        } catch (const ProviderError &e) {
            std::fprintf(stderr, "proxy: %s\n", e.what());
            return "/blocked";
        }
    };
    std::string out;
    size_t pos = 0;
    while (pos < text.size()) {
        const auto end = std::min(text.find('\n', pos), text.size());
        auto line = text.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] != '#') {
            line = rewrite(line);
        } else if (const auto at = line.find("URI=\""); at != std::string::npos) {
            const auto start = at + 5, close = line.find('"', start);
            if (close != std::string::npos) line.replace(start, close - start, rewrite(line.substr(start, close - start)));
        }
        out += line + "\n";
    }
    return out;
}

// If the playlist is fMP4 that can become MPEG-TS, notes its segments for
// relay() and drops the initialization segment, which MPEG-TS does not have.
std::string HlsProxy::convertPlaylist(const Url &base, const std::string &text) {
    const auto media = parseHls(text);
    if (media.map.empty() || media.byteRanges || text.find("#EXT-X-KEY:") != std::string::npos) return text;
    std::string out;
    std::map<std::string, std::shared_ptr<const Mp4Init>> found;
    std::shared_ptr<const Mp4Init> init;
    // FFmpeg adds up the durations to find where a segment starts, and drops a
    // key frame that lies a hair before that, losing a whole segment. So all
    // but the first segment start a little early on paper, audio the most.
    double early = 0;
    std::vector<std::string> lines;
    size_t lastDuration = 0;
    for (size_t pos = 0; pos < text.size();) {
        const auto end = std::min(text.find('\n', pos), text.size());
        lines.push_back(text.substr(pos, end - pos));
        pos = end + 1;
        if (lines.back().rfind("#EXTINF:", 0) == 0) lastDuration = lines.size() - 1;
    }
    auto addToDuration = [](std::string &line, double seconds) {
        const auto comma = line.find(',');
        char number[32];
        std::snprintf(number, sizeof number, "#EXTINF:%.6f", std::atof(line.c_str() + 8) + seconds);
        line = number + (comma == std::string::npos ? "," : line.substr(comma));
    };
    bool firstDuration = true;
    for (size_t i = 0; i < lines.size(); ++i) {
        auto &line = lines[i];
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.rfind("#EXT-X-MAP:", 0) == 0) {
            const auto url = server_.mediaUrl(base, parseHls(line).map);
            std::string body;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (const auto it = current_.files.find(url.path); it != current_.files.end()) body = it->second;
            }
            if (body.empty()) body = server_.fetch(url, stop_);
            if (isPicture(body)) throw RefusedError();
            init = std::make_shared<const Mp4Init>(parseMp4Init(unwrapSegment(std::move(body))));
            if (init->empty()) {
                std::fprintf(stderr, "proxy: %s: not converted, so seeking may fail\n", base.path.c_str());
                return text;
            }
            const bool video = std::any_of(init->begin(), init->end(), [](const Mp4Track &t) { return t.video(); });
            early = video ? 0.15 : 0.25;
            continue;
        }
        if (line.rfind("#EXTINF:", 0) == 0) {
            if (firstDuration && i != lastDuration && std::atof(line.c_str() + 8) > 1) {
                addToDuration(line, -early);
                addToDuration(lines[lastDuration], early);
            }
            firstDuration = false;
        } else if (!line.empty() && line[0] != '#') {
            if (!init) return text;
            found[server_.mediaUrl(base, line).path] = init;
        }
        out += line + "\n";
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &entry : found) inits_[entry.first] = std::move(entry.second);
    return out;
}

std::shared_ptr<const Mp4Init> HlsProxy::initOf(const Url &segment) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = inits_.find(segment.path);
    return it == inits_.end() ? nullptr : it->second;
}

// What relay() would send for this file.
std::string HlsProxy::wholeFile(const Url &url, std::string body) {
    if (isPicture(body)) throw RefusedError();
    body = unwrapSegment(std::move(body));
    const auto init = initOf(url);
    if (!init) return body;
    std::string out;
    Fmp4ToTs convert(init);
    convert.feed(body.data(), body.size(), [&](const char *data, size_t size) {
        out.append(data, size);
        return true;
    });
    convert.finish();
    return out;
}

// Passes a media file to mpv as it arrives, without its PNG wrapping and with
// fMP4 converted. If the file turns out to be a playlist, it sends nothing. A
// picture without a segment is a refusal: it is not passed on, nor asked for again.
HlsProxy::Relay HlsProxy::relay(int fd, const Url &url, std::string &playlist) {
    Outbox out(fd);
    bool started = false, clientGone = false, refused = false;
    size_t delivered = 0; // of the unwrapped file
    std::string malformed; // set when the segment could not be converted
    const auto init = initOf(url);
    std::optional<Fmp4ToTs> convert;
    if (init) convert.emplace(init);
    const ByteSink toPlayer = [&](const char *data, size_t size) {
        if (!started) {
            started = true;
            out.add("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                    "Transfer-Encoding: chunked\r\nConnection: keep-alive\r\n\r\n");
        }
        clientGone = !out.chunk(data, size);
        return !clientGone;
    };
    for (int attempt = 1;; ++attempt) {
        SegmentUnwrapper unwrapper;
        std::string beginning; // until there is enough to tell a playlist from media
        bool media = false;
        size_t skip = delivered; // already sent by an earlier attempt
        const ByteSink send = [&](const char *data, size_t size) {
            const auto known = std::min(skip, size);
            skip -= known;
            if (known == size) return true;
            delivered += size - known;
            if (!convert) return toPlayer(data + known, size - known);
            try { // no exception may pass through libcurl
                return convert->feed(data + known, size - known, toPlayer);
            } catch (const std::exception &e) {
                malformed = e.what();
                return false;
            }
        };
        try {
            server_.stream(url, stop_, [&](const char *data, size_t size) {
                if (media) return unwrapper.feed(data, size, send);
                beginning.append(data, size);
                if (beginning.size() < 12 || isPlaylist(beginning)) return beginning.size() <= maxPlaylist;
                if ((refused = isWebp(beginning))) return false;
                media = true;
                return unwrapper.feed(beginning.data(), beginning.size(), send);
            });
            if (!media && isPlaylist(beginning)) {
                playlist = std::move(beginning);
                return Relay::IsPlaylist;
            }
            if (!media) unwrapper.feed(beginning.data(), beginning.size(), send);
            unwrapper.finish(send);
            if ((refused = unwrapper.picture())) throw RefusedError();
            if (convert && malformed.empty()) convert->finish();
            if (!malformed.empty()) throw ProviderError(malformed);
            if (!started)
                out.add("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: keep-alive\r\n\r\n");
            else
                out.add("0\r\n\r\n");
            return out.drain(stop_) ? Relay::Sent : Relay::CutShort;
        } catch (const ProviderError &e) {
            if (stop_ || clientGone) return Relay::CutShort; // mpv seeked or closed the file
            if (refused) {
                if (!started) throw RefusedError();
                return Relay::Refused;
            }
            std::fprintf(stderr, "proxy: %s: %s\n", url.path.c_str(), malformed.empty() ? e.what() : malformed.c_str());
            const bool retry = attempt < 3 && malformed.empty() && !dynamic_cast<const StatusError *>(&e);
            if (retry) continue;
            if (!started) throw;
            break; // without a final chunk, so mpv can tell it is cut short
        }
    }
    out.drain(stop_);
    return Relay::CutShort;
}

// Answers one request. True = the connection can take another.
bool HlsProxy::serve(int fd) {
    std::string request;
    char buffer[2048];
    while (request.find("\r\n\r\n") == std::string::npos) {
        if (request.size() > 16 * 1024 || !ready(fd, POLLIN, stop_, 60)) return false;
        const auto n = recv(fd, buffer, sizeof buffer, 0);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        if (n <= 0) { // mpv closed it, so nothing is lost by a reset
            linger reset{};
            reset.l_onoff = 1; // l_linger = 0: leave no TIME_WAIT socket behind
            setsockopt(fd, SOL_SOCKET, SO_LINGER, &reset, sizeof reset);
            return false;
        }
        request.append(buffer, size_t(n));
    }

    std::string status = "200 OK", extra, body;
    size_t first = 0, last = SIZE_MAX;
    const bool ranged = parseRange(request, first, last);
    const auto space = request.find(' '), pathEnd = request.find(' ', space + 1);
    const bool head = request.compare(0, 5, "HEAD ") == 0;
    Url url = server_.config().server;
    url.path = pathEnd == std::string::npos ? "" : request.substr(space + 1, pathEnd - space - 1);
    if ((!head && request.compare(0, 4, "GET ") != 0) || url.path.empty() || url.path[0] != '/') {
        status = "400 Bad Request";
    } else if (url.path != alivePath) {
        const bool subtitle = url.path.rfind(subtitlePrefix, 0) == 0;
        int stream;
        bool denied;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stream = routed_;
            denied = denied_ && !subtitle;
        }
        // Before mpv hears of it, so that its own error always comes second.
        const auto refuse = [&] {
            std::fprintf(stderr, "proxy: %s: refused by the server\n", url.path.c_str());
            std::lock_guard<std::mutex> lock(mutex_);
            if (!subtitle && stream == routed_) denied_ = refused_ = true;
        };
        if (denied) status = "403 Forbidden"; // FFmpeg tries again, and goes on to the next segment
        else try {
            if (subtitle) {
                url.path.erase(0, sizeof subtitlePrefix - 1);
                const auto playlist = parseHls(server_.fetch(url, stop_));
                if (!playlist.valid || playlist.uris.size() != 1)
                    throw ProviderError("a subtitle split into " + std::to_string(playlist.uris.size()) + " files");
                url = server_.mediaUrl(url, playlist.uris[0]);
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (const auto it = current_.files.find(url.path); it != current_.files.end()) body = it->second;
            }
            if (!body.empty()) {
                body = wholeFile(url, std::move(body));
            } else {
                if (head || first > 0 || last != SIZE_MAX)
                    body = wholeFile(url, server_.fetch(url, stop_));
                else if (const auto result = relay(fd, url, body); result != Relay::IsPlaylist) {
                    if (result == Relay::Refused) refuse();
                    return result == Relay::Sent;
                }
            }
            if (isPlaylist(body)) body = rewritePlaylist(url, convertPlaylist(url, body));
        } catch (const RefusedError &) {
            refuse();
            status = "403 Forbidden";
        } catch (const ProviderError &e) {
            std::fprintf(stderr, "proxy: %s: %s\n", url.path.c_str(), e.what());
            status = "502 Bad Gateway";
        }
    }

    if (status[0] != '2') first = 0; // the range is of a file there is none of
    size_t size = body.size();
    if (status[0] == '2' && ranged) {
        if (first < body.size()) {
            last = std::min(last, body.size() - 1);
            size = last - first + 1;
            status = "206 Partial Content";
            extra = "Content-Range: bytes " + std::to_string(first) + "-" + std::to_string(last) + "/" +
                    std::to_string(body.size()) + "\r\n";
        } else {
            status = "416 Range Not Satisfiable";
            extra = "Content-Range: bytes */" + std::to_string(body.size()) + "\r\n";
            first = size = 0;
        }
    }
    const auto header = "HTTP/1.1 " + status + "\r\nContent-Type: " +
                        (isPlaylist(body) ? "application/vnd.apple.mpegurl" : "application/octet-stream") +
                        "\r\nContent-Length: " + std::to_string(size) +
                        "\r\nAccept-Ranges: bytes\r\nConnection: keep-alive\r\n" + extra + "\r\n";
    Outbox out(fd);
    out.add(head ? header : header + body.substr(first, size));
    return out.drain(stop_);
}

} // namespace pp
