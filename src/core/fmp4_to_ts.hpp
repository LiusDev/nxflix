// Repackages fragmented MP4 as MPEG-TS, without touching the encoded media.
//
// FFmpeg's HLS reader loses its place when it seeks away from an fMP4 segment
// it has not finished: it then skips everything to the end of the film. With
// segments of 20 seconds nearly every seek does that. It handles MPEG-TS well.
#pragma once
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "segment.hpp"

namespace pp {

struct Mp4Track {
    enum class Codec { H264, Hevc, Aac, Ac3, Eac3 };
    uint32_t id = 0;
    Codec codec = Codec::H264;
    uint32_t timescale = 0;
    int64_t shift = 0;      // from the edit list, in timescale units
    std::string parameters; // H.264 and HEVC: parameter sets, with start codes
    int lengthSize = 4;     // H.264 and HEVC: bytes in a NAL unit's length
    uint8_t adts[3] = {};   // AAC: profile, frequency index, channels
    uint32_t defaultDuration = 0, defaultSize = 0, defaultFlags = 0;

    bool video() const { return codec == Codec::H264 || codec == Codec::Hevc; }
};
using Mp4Init = std::vector<Mp4Track>;

// Reads an initialization segment. Empty when any track cannot go into
// MPEG-TS; the stream must then be left as it is.
Mp4Init parseMp4Init(const std::string &file);

// Converts one media segment, piece by piece.
class Fmp4ToTs {
public:
    explicit Fmp4ToTs(std::shared_ptr<const Mp4Init> init);
    // False once `out` says stop. Throws ProviderError on a malformed segment.
    bool feed(const char *data, size_t size, const ByteSink &out);
    void finish() const; // throws if the segment ended too early

private:
    struct Sample {
        size_t track;
        uint64_t offset; // in the segment
        uint32_t size;
        int64_t dts, pts; // 90 kHz
        bool key;
    };
    void readFragment(const std::string &moof, uint64_t start);
    void writeSample(const Sample &sample, const char *data);
    void writePacket(uint16_t pid, bool start, const std::string &payload, size_t &at, int64_t pcr, bool key);
    void writeTables();

    std::shared_ptr<const Mp4Init> init_;
    std::string in_;       // bytes that have arrived but are not used yet
    uint64_t position_ = 0; // of in_ in the segment
    uint64_t skipTo_ = 0;   // everything before this is not needed
    std::deque<Sample> samples_; // of the current fragment, by offset
    std::string ts_;       // output not yet handed over
    std::vector<int> counters_; // continuity, per PID: PAT, PMT, tracks
    std::vector<int64_t> lastDts_; // per track
};

} // namespace pp
