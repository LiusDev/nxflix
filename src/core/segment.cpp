#include "segment.hpp"

#include <algorithm>

namespace pp {

bool SegmentUnwrapper::feed(const char *data, size_t size, const ByteSink &out) {
    static const std::string signature("\x89PNG\r\n\x1a\n", 8);
    while (size > 0) {
        size_t used = size;
        switch (state_) {
        case State::Rest:
            end_ = false;
            return out(data, size);
        case State::Ignore:
            return true;
        case State::Media:
        case State::Skip:
            used = size_t(std::min<uint64_t>(left_, size));
            if (state_ == State::Media && !out(data, used)) return false;
            left_ -= used;
            if (left_ > 0) break;
            if (state_ == State::Media) {
                state_ = State::Skip;
                left_ = 4; // CRC
            } else {
                state_ = !end_ ? State::ChunkHeader : mediaSeen_ ? State::Ignore : State::Rest;
            }
            break;
        case State::Signature:
        case State::ChunkHeader: // 4-byte big-endian length, 4-byte type
            used = std::min(size, 8 - held_.size());
            held_.append(data, used);
            if (state_ == State::Signature) {
                if (signature.compare(0, held_.size(), held_) != 0) {
                    state_ = State::Rest;
                    if (!finish(out)) return false;
                } else if (held_.size() == 8) {
                    held_.clear();
                    state_ = State::ChunkHeader;
                }
            } else if (held_.size() == 8) {
                for (int i = 0; i < 4; ++i) left_ = left_ << 8 | uint8_t(held_[i]);
                end_ = held_.compare(4, 4, "IEND") == 0;
                const bool media = left_ > 0 && held_.compare(4, 4, "raWa") == 0;
                mediaSeen_ = mediaSeen_ || media;
                state_ = media ? State::Media : State::Skip;
                if (!media) left_ += 4;
                held_.clear();
            }
            break;
        }
        data += used;
        size -= used;
    }
    return true;
}

bool SegmentUnwrapper::finish(const ByteSink &out) {
    if (state_ == State::ChunkHeader || held_.empty()) return true;
    const auto rest = std::move(held_);
    held_.clear();
    return out(rest.data(), rest.size());
}

std::string unwrapSegment(std::string body) {
    if (body.empty() || body[0] != '\x89') return body;
    SegmentUnwrapper unwrapper;
    std::string media;
    const ByteSink collect = [&](const char *data, size_t size) {
        media.append(data, size);
        return true;
    };
    unwrapper.feed(body.data(), body.size(), collect);
    unwrapper.finish(collect);
    return media.empty() || !unwrapper.complete() ? body : media;
}

bool isWebp(const std::string &beginning) {
    return beginning.size() >= 12 && beginning.compare(0, 4, "RIFF") == 0 && beginning.compare(8, 4, "WEBP") == 0;
}

bool isPicture(const std::string &body) {
    if (isWebp(body)) return true;
    if (body.empty() || body[0] != '\x89') return false;
    SegmentUnwrapper unwrapper;
    unwrapper.feed(body.data(), body.size(), [](const char *, size_t) { return true; });
    return unwrapper.picture();
}

} // namespace pp
