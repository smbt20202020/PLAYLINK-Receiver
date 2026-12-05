#pragma once

#include "output/OutputDevice.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#if defined(PLAYLINK_HAS_FFMPEG)
struct AVCodecContext;
struct AVFrame;
struct SwsContext;
#endif

namespace playlink::decode {

enum class CodecKind { H264, HEVC, RawPassthrough };

struct DecoderConfig {
    CodecKind codec = CodecKind::H264;
    int width = 1920;
    int height = 1080;
    int fpsNum = 60;
    int fpsDen = 1;
    // Optional packet timestamp time base from the demuxed input stream.
    // Zero values preserve the legacy reciprocal-frame-rate fallback.
    int timeBaseNum = 0;
    int timeBaseDen = 0;
    std::vector<uint8_t> codecExtradata;
    bool preferHardwareAccel = false;
};

struct DecodedFrame {
    std::vector<uint8_t> pixels;
    int width = 1920;
    int height = 1080;
    int fpsNum = 60;
    int fpsDen = 1;
    uint64_t pts = 0;
    int64_t ptsSamples = (std::numeric_limits<int64_t>::min)();
    std::string pixelFormatName;
    int colorSpace = 0;
    int colorRange = 0;
    playlink::output::VideoFrameView AsView() const {
        playlink::output::VideoFrameView view;
        view.data = pixels.empty() ? nullptr : pixels.data();
        view.sizeBytes = pixels.size();
        view.width = width;
        view.height = height;
        view.fpsNum = fpsNum;
        view.fpsDen = fpsDen;
        view.pts = pts;
        view.ptsSamples = ptsSamples;
        return view;
    }
};

struct DecoderStats {
    bool initialized = false;
    bool hardwareAccelActive = false;
    uint64_t packetsConsumed = 0;
    uint64_t framesDecoded = 0;
    std::string lastError;
};

class FrameDecoder {
public:
    FrameDecoder() = default;
    ~FrameDecoder();
    FrameDecoder(const FrameDecoder&) = delete;
    FrameDecoder& operator=(const FrameDecoder&) = delete;

    bool Initialize(const DecoderConfig& config, std::string& outError);
    bool DecodePacket(const uint8_t* packetData, std::size_t packetSize, int64_t pts, int64_t dts,
                      DecodedFrame& outFrame, std::string& outError);
    bool TryPopDecodedFrame(DecodedFrame& outFrame) {
        if (decodedFrames_.empty()) return false;
        outFrame = std::move(decodedFrames_.front());
        decodedFrames_.pop_front();
        return true;
    }
    void Shutdown();
    DecoderStats GetStats() const { return stats_; }

private:
    DecoderConfig config_;
    DecoderStats stats_;
    std::deque<DecodedFrame> decodedFrames_;
#if defined(PLAYLINK_HAS_FFMPEG)
    AVCodecContext* codecContext_ = nullptr;
    AVFrame* frame_ = nullptr;
    SwsContext* swsContext_ = nullptr;
#endif
};

} // namespace playlink::decode
