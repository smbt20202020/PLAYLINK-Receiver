#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#if defined(PLAYLINK_HAS_FFMPEG)
extern "C" {
#include <libavutil/channel_layout.h>
}
struct AVCodecContext;
struct AVFrame;
struct SwrContext;
#endif

namespace playlink::decode {

struct AudioDecoderConfig {
    int codecId = 0;
    int sampleRate = 48000;
    int channels = 2;
    int timeBaseNum = 1;
    int timeBaseDen = 90000;
    std::vector<uint8_t> codecExtradata;
};

struct DecodedAudioFrame {
    // Planar float PCM: all samples for channel 0, then channel 1.
    std::vector<float> samples;
    int sampleRate = 48000;
    int channels = 2;
    int sampleCount = 0;
    int64_t ptsSamples = (std::numeric_limits<int64_t>::min)();
};

struct AudioDecoderStats {
    bool initialized = false;
    uint64_t packetsConsumed = 0;
    uint64_t framesDecoded = 0;
    std::string lastError;
};

class AudioDecoder {
public:
    AudioDecoder() = default;
    ~AudioDecoder();
    AudioDecoder(const AudioDecoder&) = delete;
    AudioDecoder& operator=(const AudioDecoder&) = delete;

    bool Initialize(const AudioDecoderConfig& config, std::string& outError);
    bool DecodePacket(const uint8_t* packetData, std::size_t packetSize,
                      int64_t pts, int64_t dts,
                      DecodedAudioFrame& outFrame, std::string& outError);
    bool TryPopDecodedFrame(DecodedAudioFrame& outFrame) {
        if (decodedFrames_.empty()) return false;
        outFrame = std::move(decodedFrames_.front());
        decodedFrames_.pop_front();
        return true;
    }
    void Shutdown();
    AudioDecoderStats GetStats() const { return stats_; }

private:
    AudioDecoderConfig config_;
    AudioDecoderStats stats_;
    std::deque<DecodedAudioFrame> decodedFrames_;
#if defined(PLAYLINK_HAS_FFMPEG)
    AVCodecContext* codecContext_ = nullptr;
    AVFrame* frame_ = nullptr;
    SwrContext* resampler_ = nullptr;
    AVChannelLayout resamplerInputLayout_{};
    int resamplerInputRate_ = 0;
    int resamplerInputFormat_ = -1;
#endif
};

} // namespace playlink::decode
