// The stream made by tests/long_segments.py: conversion to MPEG-TS, and seeking.
#include <curl/curl.h>

#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <thread>

#include "../src/core/backend_media_provider.hpp"
#include "../src/core/fmp4_to_ts.hpp"
#include "../src/platform/curl_http_client.hpp"
#include "../src/platform/hls_proxy.hpp"
#include "../src/platform/mpv_player.hpp"
#include "check.hpp"

using namespace pp;
using State = PlaybackSession::State;

static std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// "" if the conversion fails
static std::string convert(const std::shared_ptr<const Mp4Init> &init, const std::string &file, size_t step) {
    std::string out;
    const ByteSink collect = [&](const char *data, size_t size) {
        out.append(data, size);
        return true;
    };
    try {
        Fmp4ToTs converter(init);
        for (size_t at = 0; at < file.size(); at += step)
            converter.feed(file.data() + at, std::min(step, file.size() - at), collect);
        converter.finish();
    } catch (const ProviderError &) {
        return "";
    }
    return out;
}

// What ffmpeg decodes from a file: a checksum of every frame.
static std::string frames(const std::string &file) {
    const auto command = "ffmpeg -v error -i " + file + " -f framehash -hash md5 - | grep -v '^#' | awk -F, '{print $NF}'";
    std::string out;
    if (std::FILE *pipe = popen(command.c_str(), "r")) {
        char buffer[4096];
        while (const size_t n = std::fread(buffer, 1, sizeof buffer, pipe)) out.append(buffer, n);
        pclose(pipe);
    }
    return out;
}

static void checkConversion(const std::string &folder) {
    CHECK(parseMp4Init("").empty());
    for (int i = 0; i < 5; ++i) {
        const auto base = folder + "/t" + std::to_string(i) + "/";
        const auto header = readFile(base + "init.mp4"), segment = readFile(base + "index1.m4s");
        const auto init = std::make_shared<const Mp4Init>(parseMp4Init(header));
        CHECK(init->size() == 1 && (*init)[0].video() == (i == 0));
        const auto ts = convert(init, segment, segment.size());
        CHECK(!ts.empty() && ts.size() % 188 == 0);
        for (const size_t step : {7, 1000, 16384}) CHECK(convert(init, segment, step) == ts);
        const auto name = folder + "/check" + std::to_string(i);
        std::ofstream(name + ".ts", std::ios::binary) << ts;
        std::ofstream(name + ".mp4", std::ios::binary) << header << segment;
        const auto expected = frames(name + ".mp4");
        CHECK(expected.size() > 1000 && frames(name + ".ts") == expected);
        // Damaged files must fail cleanly; the sanitizers watch the memory.
        CHECK(convert(init, segment.substr(0, segment.size() / 2), 5000).empty());
        for (size_t at = 0; at < 600; ++at) {
            auto damaged = segment.substr(0, 60000);
            damaged[at] = char(damaged[at] ^ (at % 2 ? 0xFF : 0x81));
            convert(init, damaged, 5000);
            if (at >= header.size()) continue;
            damaged = header;
            damaged[at] = char(damaged[at] ^ 0xFF);
            const auto other = std::make_shared<const Mp4Init>(parseMp4Init(damaged));
            if (!other->empty()) convert(other, segment.substr(0, 60000), 5000);
        }
    }
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    checkConversion(argv[2]);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const auto config = parseConfig("{\"serverApi\":\"backend\",\"preferredAudioLanguage\":\"vie\",\"serverBaseUrl\":\"" +
                                    std::string(argv[1]) + "\"}").config;
    CurlHttpClient http;
    HlsProxy proxy(config, http);
    BackendMediaProvider provider(config, http, [&](const StreamRequest &r) { return proxy.route(r); });
    PlayerOptions options;
    options.audioLanguage = options.subtitleLanguage = "vie";
    options.configDir = "romfs/mpv";
    options.singleSegment = true;
    options.videoOutput = options.audioOutput = "null";
    options.hardwareDecoder = "no";
    MpvPlayer player(options);
    PlaybackSession session(player);
    const CancelFlag go{false};
    const auto &status = player.status();
    auto until = [&](const std::function<bool()> &done) {
        for (int i = 0; i < 1600; ++i) {
            for (const auto &event : player.poll()) session.handle(event);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    for (int round = 0; round < 3; ++round) {
        session.resolved(session.begin(), provider.getPlayback("m", "", 200, go));
        CHECK(until([&] { return session.state() == State::Playing && status.position > 0.2 && status.audio.size() == 2; }));
        CHECK(status.codec == "h264" && status.height == 180 && status.duration > 79 && status.duration < 81);
        CHECK(status.audio.size() == 2 && status.audio[1].language == "vie" && status.audio[1].selected);
        // Forward and back, over and within segments, and close to a boundary
        for (const double target : {47.0, 57.0, 7.0, 67.0, 40.0, 19.5, 30.0}) {
            player.seekTo(target);
            CHECK(until([&] { return status.position > target - 0.3 && status.position < target + 1.5; }));
            const double at = status.position;
            CHECK(until([&] { return status.position > at + 0.5; })); // still decoding
            CHECK(status.position < target + 3);
        }
        session.cancel();
    }
    // To the end, across a boundary
    session.resolved(session.begin(), provider.getPlayback("m", "", 200, go));
    CHECK(until([&] { return session.state() == State::Playing && status.position > 0.1; }));
    // A paused film goes on loading
    player.togglePause();
    CHECK(until([&] { return status.paused && status.bufferedUntil > 75; }));
    CHECK(status.position < 5);
    player.togglePause();
    player.seekTo(status.position + 58);
    CHECK(until([&] { return status.position > 61.5; }));
    player.seekTo(status.position + 17);
    CHECK(until([&] { return session.state() == State::Idle; }));
    return report("long_segments");
}
