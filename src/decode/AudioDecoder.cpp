#include "decode/AudioDecoder.hpp"
#include "decode/DecodedTimestamp.hpp"
#include "decode/AudioSampleBuffer.hpp"
#include "decode/AudioResampleCapacity.hpp"
#include "decode/ResampledAudioTimestamp.hpp"

#include <cstring>
#include <limits>
#include <utility>

#if defined(PLAYLINK_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/mathematics.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}
#endif

namespace playlink::decode {

AudioDecoder::~AudioDecoder() {
    Shutdown();
}

bool AudioDecoder::Initialize(const AudioDecoderConfig& config, std::string& outError) {
    outError.clear();
    Shutdown();
    if (config.codecId <= 0 || config.sampleRate <= 0 ||
        config.channels <= 0 || config.channels > 8 ||
        config.timeBaseNum <= 0 || config.timeBaseDen <= 0) {
        outError = "Invalid audio decoder configuration.";
        stats_.lastError = outError;
        return false;
    }
#if defined(PLAYLINK_HAS_FFMPEG)
    const auto codecId = static_cast<AVCodecID>(config.codecId);
    const AVCodec* codec = avcodec_find_decoder(codecId);
    if (!codec) {
        outError = "FFmpeg audio decoder was not found.";
        stats_.lastError = outError;
        return false;
    }
    codecContext_ = avcodec_alloc_context3(codec);
    if (!codecContext_) {
        outError = "Could not allocate FFmpeg audio decoder context.";
        stats_.lastError = outError;
        return false;
    }
    codecContext_->sample_rate = config.sampleRate;
    av_channel_layout_default(&codecContext_->ch_layout, config.channels);
    codecContext_->pkt_timebase = AVRational{config.timeBaseNum, config.timeBaseDen};
    if (!config.codecExtradata.empty()) {
        if (config.codecExtradata.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
            outError = "Audio codec initialization data is too large.";
            Shutdown();
            stats_.lastError = outError;
            return false;
        }
        const int extraSize = static_cast<int>(config.codecExtradata.size());
        codecContext_->extradata = static_cast<uint8_t*>(av_mallocz(
            static_cast<std::size_t>(extraSize) + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!codecContext_->extradata) {
            outError = "Could not allocate audio codec initialization data.";
            Shutdown();
            stats_.lastError = outError;
            return false;
        }
        std::memcpy(codecContext_->extradata, config.codecExtradata.data(), config.codecExtradata.size());
        codecContext_->extradata_size = extraSize;
    }
    if (avcodec_open2(codecContext_, codec, nullptr) < 0) {
        outError = "Could not open FFmpeg audio decoder.";
        Shutdown();
        stats_.lastError = outError;
        return false;
    }
    frame_ = av_frame_alloc();
    if (!frame_) {
        outError = "Could not allocate FFmpeg audio frame.";
        Shutdown();
        stats_.lastError = outError;
        return false;
    }
#else
    (void)config;
    outError = "FFmpeg support is not enabled in this build.";
    stats_.lastError = outError;
    return false;
#endif
    config_ = config;
    stats_ = {};
    stats_.initialized = true;
    return true;
}

bool AudioDecoder::DecodePacket(const uint8_t* packetData, std::size_t packetSize,
                                int64_t pts, int64_t dts,
                                DecodedAudioFrame& outFrame, std::string& outError) {
    outError.clear();
    outFrame = {};
    if (!stats_.initialized) {
        outError = "Audio decoder is not initialized.";
        stats_.lastError = outError;
        return false;
    }
    if (!packetData || packetSize == 0 ||
        packetSize > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        outError = "Invalid compressed audio packet size.";
        stats_.lastError = outError;
        return false;
    }
#if defined(PLAYLINK_HAS_FFMPEG)
    const auto drainFrames = [&]() -> bool {
        for (;;) {
            const int result = avcodec_receive_frame(codecContext_, frame_);
            if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) return true;
            if (result < 0) {
                outError = "FFmpeg failed while decoding audio.";
                stats_.lastError = outError;
                return false;
            }
            const AVChannelLayout* inputLayout = &frame_->ch_layout;
            if (inputLayout->nb_channels <= 0) inputLayout = &codecContext_->ch_layout;
            if (inputLayout->nb_channels <= 0 || frame_->sample_rate <= 0 ||
                frame_->nb_samples <= 0) {
                outError = "FFmpeg returned invalid decoded audio parameters.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }

            const auto inputFormat = static_cast<AVSampleFormat>(frame_->format);
            const bool resamplerChanged = !resampler_ ||
                resamplerInputRate_ != frame_->sample_rate ||
                resamplerInputFormat_ != static_cast<int>(inputFormat) ||
                av_channel_layout_compare(&resamplerInputLayout_, inputLayout) != 0;
            if (resampler_ && resamplerChanged) {
                // Do not silently discard samples buffered by the previous
                // resampler configuration. The caller must reconnect and
                // establish a fresh A/V timeline for a format change.
                outError = "Audio sample format changed during reception; reconnect is required to preserve timing.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }
            if (resamplerChanged) {
                av_channel_layout_uninit(&resamplerInputLayout_);
                if (av_channel_layout_copy(&resamplerInputLayout_, inputLayout) < 0) {
                    outError = "Could not copy decoded audio channel layout.";
                    stats_.lastError = outError;
                    av_frame_unref(frame_);
                    return false;
                }
                AVChannelLayout outputLayout{};
                av_channel_layout_default(&outputLayout, 2);
                const int resampleSetup = swr_alloc_set_opts2(
                    &resampler_, &outputLayout, AV_SAMPLE_FMT_FLTP, 48000,
                    inputLayout, inputFormat, frame_->sample_rate, 0, nullptr);
                av_channel_layout_uninit(&outputLayout);
                if (resampleSetup < 0 || !resampler_ || swr_init(resampler_) < 0) {
                    outError = "Could not initialize 48 kHz stereo audio conversion.";
                    stats_.lastError = outError;
                    av_frame_unref(frame_);
                    return false;
                }
                resamplerInputRate_ = frame_->sample_rate;
                resamplerInputFormat_ = static_cast<int>(inputFormat);
            }

            const int64_t resamplerDelayInputSamples =
                swr_get_delay(resampler_, frame_->sample_rate);
            int64_t resampleInputSamples = 0;
            if (!TryGetResampleInputSampleCount(
                    resamplerDelayInputSamples, frame_->nb_samples, resampleInputSamples)) {
                outError = "Decoded audio resampler delay or frame sample count is invalid.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }
            const int64_t capacity64 = av_rescale_rnd(
                resampleInputSamples, 48000, frame_->sample_rate, AV_ROUND_UP);
            int capacity = 0;
            if (!TryNarrowResampleCapacity(capacity64, 192000, capacity)) {
                outError = "Decoded audio frame exceeds the supported conversion buffer.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }
            DecodedAudioFrame decoded;
            decoded.samples.resize(static_cast<std::size_t>(capacity) * 2U);
            uint8_t* outputPlanes[2] = {
                reinterpret_cast<uint8_t*>(decoded.samples.data()),
                reinterpret_cast<uint8_t*>(decoded.samples.data() + capacity)
            };
            const int converted = swr_convert(
                resampler_, outputPlanes, capacity,
                const_cast<const uint8_t**>(frame_->extended_data), frame_->nb_samples);
            if (converted < 0) {
                outError = "FFmpeg could not convert decoded audio to planar float PCM.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }
            if (!CompactPlanarFloatSamples(decoded.samples, static_cast<std::size_t>(capacity),
                                           static_cast<std::size_t>(converted))) {
                outError = "FFmpeg returned an invalid planar audio sample buffer size.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }
            decoded.sampleRate = 48000;
            decoded.channels = 2;
            decoded.sampleCount = converted;
            const int64_t framePts = ResolveDecodedTimestamp(
                frame_->best_effort_timestamp, frame_->pts);
            if (framePts == AV_NOPTS_VALUE) {
                decoded.ptsSamples = (std::numeric_limits<int64_t>::min)();
            } else {
                const int64_t framePtsSamples =
                    av_rescale_q(framePts, codecContext_->pkt_timebase, AVRational{1, 48000});
                if (!ResolveResampledAudioStartPts(framePtsSamples, resamplerDelayInputSamples,
                                                   frame_->sample_rate, decoded.ptsSamples)) {
                    outError = "Could not safely account for audio resampler delay in the presentation timestamp.";
                    stats_.lastError = outError;
                    av_frame_unref(frame_);
                    return false;
                }
            }
            if (converted > 0) {
                if (decodedFrames_.size() >= 8) {
                    outError = "Audio decoder output queue is full; audio consumer is falling behind.";
                    stats_.lastError = outError;
                    av_frame_unref(frame_);
                    return false;
                }
                decodedFrames_.push_back(std::move(decoded));
                ++stats_.framesDecoded;
            }
            av_frame_unref(frame_);
        }
    };

    if (!drainFrames()) return false;
    AVPacket* packet = av_packet_alloc();
    if (!packet) {
        outError = "Could not allocate FFmpeg audio packet.";
        stats_.lastError = outError;
        return false;
    }
    if (av_new_packet(packet, static_cast<int>(packetSize)) < 0) {
        av_packet_free(&packet);
        outError = "Could not allocate FFmpeg audio packet payload.";
        stats_.lastError = outError;
        return false;
    }
    std::memcpy(packet->data, packetData, packetSize);
    packet->pts = pts;
    packet->dts = dts;
    int sendResult = avcodec_send_packet(codecContext_, packet);
    if (sendResult == AVERROR(EAGAIN) && drainFrames()) {
        sendResult = avcodec_send_packet(codecContext_, packet);
    }
    av_packet_free(&packet);
    if (sendResult < 0) {
        outError = "FFmpeg rejected the compressed audio packet.";
        stats_.lastError = outError;
        return false;
    }
    ++stats_.packetsConsumed;
    if (!drainFrames()) return false;
    if (!decodedFrames_.empty()) {
        outFrame = std::move(decodedFrames_.front());
        decodedFrames_.pop_front();
    }
    return true;
#else
    (void)packetData;
    (void)packetSize;
    (void)pts;
    (void)dts;
    outError = "FFmpeg support is not enabled in this build.";
    stats_.lastError = outError;
    return false;
#endif
}

void AudioDecoder::Shutdown() {
#if defined(PLAYLINK_HAS_FFMPEG)
    if (resampler_) swr_free(&resampler_);
    av_channel_layout_uninit(&resamplerInputLayout_);
    resamplerInputRate_ = 0;
    resamplerInputFormat_ = -1;
    if (frame_) av_frame_free(&frame_);
    if (codecContext_) avcodec_free_context(&codecContext_);
#endif
    decodedFrames_.clear();
    stats_.initialized = false;
}

} // namespace playlink::decode
