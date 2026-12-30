#include "fmp4_to_ts.hpp"

#include <algorithm>

#include "provider.hpp"

namespace pp {
namespace {

constexpr size_t maxBox = 32 * 1024 * 1024; // moof or sample
constexpr uint16_t pmtPid = 0x1000, firstPid = 0x100;

[[noreturn]] void malformed(const char *what) {
    throw ProviderError(std::string("The server sent a malformed media segment (") + what + ").");
}

// Bounds-checked big-endian reader over part of a string.
struct Reader {
    const std::string *s;
    size_t at, end;

    size_t left() const { return end - at; }
    void skip(size_t n) {
        if (n > left()) malformed("short box");
        at += n;
    }
    uint64_t number(int bytes) {
        const size_t from = at;
        skip(size_t(bytes));
        uint64_t n = 0;
        for (int i = 0; i < bytes; ++i) n = n << 8 | uint8_t((*s)[from + size_t(i)]);
        return n;
    }
    uint32_t u32() { return uint32_t(number(4)); }
    std::string bytes(size_t n) {
        const size_t from = at;
        skip(n);
        return s->substr(from, n);
    }
    bool box(std::string &type, Reader &body) { // the next child box
        if (left() < 8) return false;
        const size_t start = at;
        uint64_t size = number(4);
        type = bytes(4);
        if (size == 1) size = number(8);
        if (size == 0) size = end - start;
        if (size < at - start || size > end - start) malformed("box size");
        body = {s, at, start + size_t(size)};
        at = body.end;
        return true;
    }
    bool find(const std::string &wanted, Reader &body) const {
        Reader r = *this;
        for (std::string type; r.box(type, body);)
            if (type == wanted) return true;
        return false;
    }
};

const std::string startCode("\0\0\0\1", 4);

// avcC and hvcC
bool readParameterSets(Reader r, bool hevc, Mp4Track &track) {
    auto units = [&](int count) {
        while (count-- > 0) track.parameters += startCode + r.bytes(size_t(r.number(2)));
    };
    r.skip(hevc ? 21 : 4);
    track.lengthSize = int(r.number(1) & 3) + 1;
    if (hevc) {
        for (int arrays = int(r.number(1)); arrays > 0; --arrays) {
            r.skip(1);
            units(int(r.number(2)));
        }
    } else {
        units(int(r.number(1) & 31));
        units(int(r.number(1)));
    }
    return !track.parameters.empty();
}

// The AudioSpecificConfig inside esds
bool readAac(Reader r, Mp4Track &track) {
    r.skip(4);
    auto descriptor = [&](int wanted) {
        if (r.left() < 2 || int(r.number(1)) != wanted) return false;
        while (r.number(1) & 0x80) {
        }
        return true;
    };
    if (!descriptor(3)) return false;
    r.skip(2);
    const auto flags = r.number(1);
    if (flags & 0x80) r.skip(2);
    if (flags & 0x40) r.skip(size_t(r.number(1)));
    if (flags & 0x20) r.skip(2);
    if (!descriptor(4)) return false;
    if (r.number(1) != 0x40) return false; // not MPEG-4 audio
    r.skip(12);
    if (!descriptor(5)) return false;
    const auto config = r.number(2);
    int type = int(config >> 11);
    const int frequency = int(config >> 7 & 15), channels = int(config >> 3 & 15);
    if (type == 5 || type == 29) type = 2; // HE-AAC: decoders find the extension themselves
    if (type < 1 || type > 4 || frequency > 12 || channels < 1 || channels > 7) return false;
    track.adts[0] = uint8_t(type - 1);
    track.adts[1] = uint8_t(frequency);
    track.adts[2] = uint8_t(channels);
    return true;
}

bool readSampleEntry(Reader stsd, Mp4Track &track) {
    stsd.skip(4);
    if (stsd.u32() != 1) return false;
    std::string type;
    Reader entry{}, config{};
    if (!stsd.box(type, entry)) return false;
    const bool avc = type == "avc1" || type == "avc3", hevc = type == "hvc1" || type == "hev1";
    if (avc || hevc) {
        track.codec = hevc ? Mp4Track::Codec::Hevc : Mp4Track::Codec::H264;
        entry.skip(78);
        return entry.find(hevc ? "hvcC" : "avcC", config) && readParameterSets(config, hevc, track);
    }
    if (type != "mp4a" && type != "ac-3" && type != "ec-3") return false;
    track.codec = type == "mp4a" ? Mp4Track::Codec::Aac : type == "ac-3" ? Mp4Track::Codec::Ac3 : Mp4Track::Codec::Eac3;
    entry.skip(8);
    if (entry.number(2) != 0) return false; // QuickTime layout
    entry.skip(18);
    return track.codec != Mp4Track::Codec::Aac || (entry.find("esds", config) && readAac(config, track));
}

bool readTrack(Reader trak, uint32_t movieTimescale, Mp4Track &track) {
    Reader tkhd{}, mdia{}, mdhd{}, minf{}, stbl{}, stsd{}, edts{}, elst{};
    if (!trak.find("tkhd", tkhd) || !trak.find("mdia", mdia) || !mdia.find("mdhd", mdhd) ||
        !mdia.find("minf", minf) || !minf.find("stbl", stbl) || !stbl.find("stsd", stsd))
        return false;
    const bool longTkhd = tkhd.u32() >> 24;
    tkhd.skip(longTkhd ? 16 : 8);
    track.id = tkhd.u32();
    const bool longMdhd = mdhd.u32() >> 24;
    mdhd.skip(longMdhd ? 16 : 8);
    track.timescale = mdhd.u32();
    if (!track.timescale) return false;
    if (trak.find("edts", edts) && edts.find("elst", elst)) {
        const int width = elst.u32() >> 24 ? 8 : 4;
        for (auto count = elst.u32(); count > 0; --count) {
            const auto duration = elst.number(width);
            const auto raw = elst.number(width);
            const int64_t mediaTime = width == 8 ? int64_t(raw) : int64_t(int32_t(raw));
            elst.skip(4);
            if (mediaTime >= 0) {
                track.shift -= mediaTime;
                break;
            }
            if (movieTimescale) track.shift += int64_t(double(duration) * track.timescale / movieTimescale);
        }
    }
    return readSampleEntry(stsd, track);
}

int64_t to90k(int64_t time, uint32_t timescale) {
    if (time / timescale > 100000000 || time / timescale < -100000000) malformed("time");
    return time / timescale * 90000 + time % timescale * 90000 / timescale;
}

uint32_t crc32(const std::string &data, size_t from) { // as MPEG-TS tables want it
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = from; i < data.size(); ++i) {
        crc ^= uint32_t(uint8_t(data[i])) << 24;
        for (int bit = 0; bit < 8; ++bit) crc = crc << 1 ^ (crc & 0x80000000 ? 0x04C11DB7 : 0);
    }
    return crc;
}

void append(std::string &out, uint64_t value, int bytes) {
    while (bytes-- > 0) out += char(value >> (8 * bytes));
}

void appendTimestamp(std::string &out, int marker, int64_t time) {
    append(out, uint64_t(marker << 4 | (time >> 30 & 7) << 1 | 1), 1);
    append(out, uint64_t((time >> 15 & 0x7FFF) << 1 | 1), 2);
    append(out, uint64_t((time & 0x7FFF) << 1 | 1), 2);
}

} // namespace

Mp4Init parseMp4Init(const std::string &file) {
    try {
        Reader moov{}, mvhd{}, mvex{};
        if (!Reader{&file, 0, file.size()}.find("moov", moov) || !moov.find("mvhd", mvhd)) return {};
        const bool longMvhd = mvhd.u32() >> 24;
        mvhd.skip(longMvhd ? 16 : 8);
        const auto movieTimescale = mvhd.u32();
        Mp4Init out;
        std::string type;
        Reader body{};
        for (Reader r = moov; r.box(type, body);) {
            if (type != "trak") continue;
            Mp4Track track;
            if (!readTrack(body, movieTimescale, track)) return {};
            out.push_back(std::move(track));
        }
        if (moov.find("mvex", mvex))
            while (mvex.box(type, body)) {
                if (type != "trex") continue;
                body.skip(4);
                const auto id = body.u32();
                for (auto &track : out) {
                    if (track.id != id) continue;
                    Reader r = body;
                    r.skip(4);
                    track.defaultDuration = r.u32();
                    track.defaultSize = r.u32();
                    track.defaultFlags = r.u32();
                }
            }
        return out.size() <= 16 ? out : Mp4Init{};
    } catch (const ProviderError &) {
        return {};
    }
}

Fmp4ToTs::Fmp4ToTs(std::shared_ptr<const Mp4Init> init) : init_(std::move(init)), counters_(init_->size() + 2, -1),
                                                            lastDts_(init_->size(), -1) {}

bool Fmp4ToTs::feed(const char *data, size_t size, const ByteSink &out) {
    in_.append(data, size);
    size_t used = 0; // of in_
    auto drop = [&](uint64_t position) {
        used = size_t(std::min<uint64_t>(position - position_, in_.size()));
    };
    while (true) {
        if (position_ + used < skipTo_) {
            // Inside mdat, or a box of no interest. Samples first.
            if (!samples_.empty()) {
                const auto &sample = samples_.front();
                if (sample.offset < position_ + used) malformed("sample order");
                if (sample.offset + sample.size > skipTo_) malformed("sample outside mdat");
                if (sample.offset + sample.size > position_ + in_.size()) {
                    drop(sample.offset);
                    break;
                }
                writeSample(sample, in_.data() + (sample.offset - position_));
                drop(sample.offset + sample.size);
                samples_.pop_front();
                continue;
            }
            drop(skipTo_);
            if (position_ + used < skipTo_) break;
        }
        Reader r{&in_, used, in_.size()};
        if (r.left() < 16) break; // even an empty box is followed by another, or ends the file
        uint64_t length = r.number(4);
        const auto type = r.bytes(4);
        if (length == 1) length = r.number(8);
        const auto start = position_ + used;
        if (length == 0) length = UINT64_MAX - start; // to the end of the file
        if (length < r.at - used) malformed("box size");
        if (type == "moof") {
            if (length > maxBox) malformed("moof size");
            if (in_.size() - used < length) break;
            readFragment(in_.substr(used, size_t(length)), start);
        } else if (type != "mdat" && !samples_.empty()) {
            // Something between moof and mdat; the samples are further on.
            if (in_.size() - used < length) break;
            used += size_t(length);
            continue;
        }
        skipTo_ = start + length;
        used = type == "moof" ? used + size_t(length) : r.at;
    }
    in_.erase(0, used);
    position_ += used;
    if (ts_.empty()) return true;
    const bool more = out(ts_.data(), ts_.size());
    ts_.clear();
    return more;
}

void Fmp4ToTs::finish() const {
    if (!samples_.empty()) malformed("ends too early");
}

void Fmp4ToTs::readFragment(const std::string &moof, uint64_t start) {
    if (!samples_.empty()) malformed("moof without mdat");
    uint64_t implicit = start; // where a traf's data begins if it does not say
    std::vector<Sample> found;
    std::string type;
    Reader all{&moof, 0, moof.size()}, body{}, traf{};
    all.box(type, body);
    while (body.box(type, traf)) {
        if (type != "traf") continue;
        Reader tfhd{}, tfdt{};
        if (!traf.find("tfhd", tfhd)) malformed("no tfhd");
        const auto flags = tfhd.u32();
        const auto id = tfhd.u32();
        size_t index = 0;
        while (index < init_->size() && (*init_)[index].id != id) ++index;
        if (index == init_->size()) continue;
        const auto &track = (*init_)[index];
        const uint64_t base = flags & 1 ? tfhd.number(8) : flags & 0x20000 ? start : implicit;
        if (flags & 2) tfhd.skip(4);
        const auto duration = flags & 8 ? tfhd.u32() : track.defaultDuration;
        const auto size = flags & 0x10 ? tfhd.u32() : track.defaultSize;
        const auto sampleFlags = flags & 0x20 ? tfhd.u32() : track.defaultFlags;
        if (!traf.find("tfdt", tfdt)) malformed("no tfdt");
        const bool longTime = tfdt.u32() >> 24;
        const auto decodeTime = tfdt.number(longTime ? 8 : 4);
        if (decodeTime >> 60) malformed("time");
        int64_t time = int64_t(decodeTime) + track.shift;
        uint64_t offset = base;
        Reader r = traf, trun{};
        while (r.box(type, trun)) {
            if (type != "trun") continue;
            const auto runFlags = trun.u32();
            const auto count = trun.u32();
            if (runFlags & 1) offset = base + uint64_t(int64_t(int32_t(trun.u32())));
            const bool hasFirst = runFlags & 4;
            const auto firstFlags = hasFirst ? trun.u32() : 0;
            for (uint32_t i = 0; i < count; ++i) {
                const auto d = runFlags & 0x100 ? trun.u32() : duration;
                const auto s = runFlags & 0x200 ? trun.u32() : size;
                auto f = runFlags & 0x400 ? trun.u32() : sampleFlags;
                if (i == 0 && hasFirst) f = firstFlags;
                const int64_t delay = runFlags & 0x800 ? int64_t(int32_t(trun.u32())) : 0;
                if (s > maxBox || found.size() > 1000000) malformed("sample size");
                if (s > 0)
                    found.push_back({index, offset, s, to90k(time, track.timescale),
                                     to90k(time + delay, track.timescale), !(f & 0x10000)});
                offset += s;
                time += d;
            }
        }
        implicit = offset;
    }
    std::stable_sort(found.begin(), found.end(), [](const Sample &a, const Sample &b) { return a.offset < b.offset; });
    samples_.assign(found.begin(), found.end());
}

// One 188-byte packet with as much of `payload` as fits.
void Fmp4ToTs::writePacket(uint16_t pid, bool start, const std::string &payload, size_t &at, int64_t pcr, bool key) {
    auto &counter = counters_[pid == 0 ? 0 : pid == pmtPid ? 1 : size_t(pid - firstPid) + 2];
    // The numbering restarts in each segment, which must be announced.
    const bool restarts = counter < 0;
    counter = (counter + 1) & 15;
    std::string field; // adaptation field, without its length byte
    if (restarts || key || pcr >= 0) {
        field += char((restarts ? 0x80 : 0) | (key ? 0x40 : 0) | (pcr >= 0 ? 0x10 : 0));
        if (pcr >= 0) append(field, uint64_t(pcr) << 15 | 0x7E00, 6);
    }
    size_t header = field.empty() ? 0 : field.size() + 1;
    const size_t size = std::min(payload.size() - at, 184 - header);
    const size_t padding = 184 - header - size;
    if (padding > 0) {
        if (field.empty() && padding > 1) field += '\0';
        header = 184 - size;
        field.append(header - 1 - field.size(), '\xFF');
    }
    ts_ += '\x47';
    append(ts_, uint64_t((start ? 0x4000 : 0) | pid), 2);
    ts_ += char((header ? 0x30 : 0x10) | counter);
    if (header) ts_ += char(header - 1);
    ts_ += field;
    ts_.append(payload, at, size);
    at += size;
}

void Fmp4ToTs::writeTables() {
    auto table = [&](uint16_t pid, int id, const std::string &content) {
        std::string s(1, '\0'); // pointer field
        append(s, uint64_t(id), 1);
        append(s, 0xB000 | (content.size() + 9), 2);
        append(s, 1, 2); // transport stream or program number
        s += std::string("\xC1\0\0", 3) + content;
        append(s, crc32(s, 1), 4);
        s.append(s.size() < 160 ? 160 - s.size() : 0, '\xFF');
        size_t at = 0;
        for (bool start = true; at < s.size(); start = false) writePacket(pid, start, s, at, -1, false);
    };
    std::string programs, streams;
    append(programs, 1, 2);
    append(programs, 0xE000 | pmtPid, 2);
    size_t clock = 0;
    while (clock < init_->size() && !(*init_)[clock].video()) ++clock;
    if (clock == init_->size()) clock = 0;
    append(streams, 0xE000 | (firstPid + clock), 2);
    append(streams, 0xF000, 2);
    for (size_t i = 0; i < init_->size(); ++i) {
        const auto codec = (*init_)[i].codec;
        const std::string registration = codec == Mp4Track::Codec::Ac3    ? "AC-3"
                                         : codec == Mp4Track::Codec::Eac3 ? "EAC3"
                                         : codec == Mp4Track::Codec::Hevc ? "HEVC"
                                                                          : "";
        append(streams, codec == Mp4Track::Codec::H264   ? 0x1B
                        : codec == Mp4Track::Codec::Hevc ? 0x24
                        : codec == Mp4Track::Codec::Aac  ? 0x0F
                        : codec == Mp4Track::Codec::Ac3  ? 0x81
                                                         : 0x87, 1);
        append(streams, 0xE000 | (firstPid + i), 2);
        append(streams, 0xF000 | (registration.empty() ? 0 : 6), 2);
        if (!registration.empty()) streams += "\x05\x04" + registration;
    }
    table(0, 0, programs);
    table(pmtPid, 2, streams);
}

void Fmp4ToTs::writeSample(const Sample &original, const char *data) {
    auto sample = original;
    const auto &track = (*init_)[sample.track];
    // MPEG-TS has no negative times, and adding an offset would put this track
    // out of step with those not converted. At the very start of a film, audio
    // from before zero is not meant to be heard, and video only decodes early.
    if (sample.pts < 0 && !track.video()) return;
    auto &last = lastDts_[sample.track];
    sample.pts = std::max<int64_t>(sample.pts, 0);
    sample.dts = std::min(std::max(sample.dts, last + 1), std::max(sample.pts, last + 1));
    last = sample.dts;
    sample.pts = std::max(sample.pts, sample.dts);
    if (counters_[0] < 0) writeTables();
    std::string media;
    media.reserve(sample.size + track.parameters.size() + 64);
    if (track.video()) {
        const bool hevc = track.codec == Mp4Track::Codec::Hevc;
        media += startCode + (hevc ? std::string("\x46\x01\x50") : std::string("\x09\xF0")); // access unit delimiter
        if (sample.key) media += track.parameters;
        for (size_t at = 0; at < sample.size;) {
            if (sample.size - at < size_t(track.lengthSize)) malformed("NAL unit");
            size_t length = 0;
            for (int i = 0; i < track.lengthSize; ++i) length = length << 8 | uint8_t(data[at++]);
            if (length > sample.size - at) malformed("NAL unit");
            if (length > 0 && (hevc ? (data[at] >> 1 & 63) != 35 : (data[at] & 31) != 9))
                media.append(startCode).append(data + at, length);
            at += length;
        }
    } else {
        if (track.codec == Mp4Track::Codec::Aac) {
            const uint64_t length = sample.size + 7;
            if (length > 0x1FFF) malformed("AAC frame");
            // Sync word and header without CRC, then the length, "variable rate", one frame
            append(media, 0xFFF1ull << 40 | uint64_t(track.adts[0]) << 38 | uint64_t(track.adts[1]) << 34 |
                              uint64_t(track.adts[2]) << 30 | length << 13 | 0x1FFF, 7);
            // The fields above fill 56 bits; the last two (frames - 1) must be zero.
            media.back() = char(uint8_t(media.back()) & 0xFC);
        }
        media.append(data, sample.size);
    }

    std::string pes("\0\0\1", 3);
    const bool both = sample.pts != sample.dts;
    const size_t length = media.size() + (both ? 13 : 8);
    append(pes, track.video() ? 0xE0 : track.codec == Mp4Track::Codec::Aac ? 0xC0 : 0xBD, 1);
    append(pes, track.video() || length > 0xFFFF ? 0 : length, 2); // 0 = until the next one
    append(pes, 0x84, 1);                                          // the media starts right after the header
    append(pes, both ? 0xC00A : 0x8005, 2);
    appendTimestamp(pes, both ? 3 : 2, sample.pts);
    if (both) appendTimestamp(pes, 1, sample.dts);
    pes += media;

    size_t at = 0;
    const bool clock = track.video() || init_->size() == 1;
    for (bool start = true; at < pes.size(); start = false)
        writePacket(uint16_t(firstPid + sample.track), start, pes, at, start && clock ? sample.dts - 9000 : -1,
                    start && sample.key);
}

} // namespace pp
