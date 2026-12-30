#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace pp {

using ByteSink = std::function<bool(const char *data, size_t size)>; // false = stop

// The backend API may wrap a media segment in a PNG file: in raWa chunks, or
// after the final IEND chunk. This takes the file piece by piece and passes on
// the segment as it arrives. A file that is not a PNG passes unchanged.
class SegmentUnwrapper {
public:
    bool feed(const char *data, size_t size, const ByteSink &out); // false once `out` says stop
    bool finish(const ByteSink &out);
    bool complete() const { return left_ == 0; } // false = the file ended inside a chunk
    bool picture() const { return state_ == State::Rest && end_; } // a whole PNG so far, with no segment

private:
    enum class State { Signature, ChunkHeader, Media, Skip, Rest, Ignore };
    State state_ = State::Signature;
    std::string held_;       // a signature or chunk header still being collected
    uint64_t left_ = 0;      // bytes left in the Media or Skip state
    bool mediaSeen_ = false; // in a raWa chunk
    bool end_ = false;       // in the IEND chunk, or right after it
};

// The same for a whole file. A PNG without a segment is returned unchanged.
std::string unwrapSegment(std::string body);

// A server that refuses to play a title may still answer 200, with a picture in
// place of the segment. Twelve bytes are enough to know a WebP file.
bool isWebp(const std::string &beginning);
bool isPicture(const std::string &body); // the whole file: WebP, or a PNG without a segment

} // namespace pp
