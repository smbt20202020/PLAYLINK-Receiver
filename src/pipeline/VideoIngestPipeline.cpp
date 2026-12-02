#include "pipeline/VideoIngestPipeline.hpp"

#include <cstdint>
#include <limits>
#include <utility>

#if defined(PLAYLINK_HAS_FFMPEG)
extern "C" {
#include <libavcodec/codec_id.h>
}
#endif

namespace playlink::pipeline {

VideoIngestPipeline::VideoIngestPipeline(ingest::SrtIngestEngine& ingestEngine)
    : ingestEngine_(ingestEngine) {}

VideoIngestPipeline::~VideoIngestPipeline() {
    Close();
}

bool VideoIngestPipeline::Open(const std::string& channelId, std::string& outError,
                               std::function<bool()> cancelCallback) {
    outError.clear();
    Close();
    if (channelId.empty()) {
        outError = "A channel ID is required to open the video pipeline.";
        return false;
    }

#if !defined(PLAYLINK_HAS_FFMPEG)
    outError = "FFmpeg support is required for the SRT video pipeline.";
    return false;
#else
    channelId_ = channelId;
    if (!demuxer_.Open(
            [this](uint8_t* buffer, int capacity, std::string& readError) {
                return ingestEngine_.PollPacket(channelId_,
                    reinterpret_cast<unsigned char*>(buffer),
                    static_cast<std::size_t>(capacity), readError);
            },
            outError, std::move(cancelCallback))) {
        Close();
        return false;
    }

    ingest::DemuxedVideoPacket firstPacket;
    if (!demuxer_.ReadNextVideoPacket(firstPacket, outError)) {
        Close();
        return false;
    }

    decode::DecoderConfig decoderConfig;
    decoderConfig.width = firstPacket.width;
    decoderConfig.height = firstPacket.height;
    decoderConfig.fpsNum = firstPacket.fpsNum;
    decoderConfig.fpsDen = firstPacket.fpsDen;
    decoderConfig.timeBaseNum = firstPacket.timeBaseNum;
    decoderConfig.timeBaseDen = firstPacket.timeBaseDen;
    decoderConfig.codecExtradata = firstPacket.codecExtradata;

    switch (static_cast<AVCodecID>(firstPacket.codecId)) {
        case AV_CODEC_ID_H264:
            decoderConfig.codec = decode::CodecKind::H264;
            break;
        case AV_CODEC_ID_HEVC:
            decoderConfig.codec = decode::CodecKind::HEVC;
            break;
        default:
            outError = "The MPEG-TS video codec is not supported by the current decoder.";
            Close();
            return false;
    }

    if (!decoder_.Initialize(decoderConfig, outError)) {
        Close();
        return false;
    }

    // Keep the first packet for ReadFrame; Open only consumes it to discover
    // the actual stream codec, dimensions and timestamp time base.
    pendingPacket_ = std::move(firstPacket);
    opened_ = true;
    return true;
#endif
}

bool VideoIngestPipeline::ReadFrame(decode::DecodedFrame& outFrame, std::string& outError) {
    outError.clear();
    outFrame = {};
    if (!opened_) {
        outError = "Video ingest pipeline is not open.";
        return false;
    }

    for (;;) {
        ingest::DemuxedVideoPacket packet;
        if (pendingPacket_) {
            packet = std::move(*pendingPacket_);
            pendingPacket_.reset();
        } else if (!demuxer_.ReadNextVideoPacket(packet, outError)) {
            return false;
        }

        // Keep FFmpeg's AV_NOPTS_VALUE/negative timestamp semantics intact
        // until the decoder maps unavailable output timestamps to zero.
        const int64_t pts = packet.pts;
        if (!decoder_.DecodePacket(packet.data.data(), packet.data.size(), pts, packet.dts, outFrame, outError)) {
            return false;
        }
        if (!outFrame.pixels.empty()) {
            return true;
        }
    }
}

bool VideoIngestPipeline::ReadAudioFrame(decode::DecodedAudioFrame& outFrame, std::string& outError) {
    outError.clear();
    outFrame = {};
    if (!opened_) {
        outError = "Video ingest pipeline is not open.";
        return false;
    }

    for (;;) {
        ingest::DemuxedAudioPacket packet;
        if (!demuxer_.ReadNextAudioPacket(packet, outError)) {
            return false;
        }
        if (!audioDecoder_.GetStats().initialized) {
            decode::AudioDecoderConfig config;
            config.codecId = packet.codecId;
            config.sampleRate = packet.sampleRate;
            config.channels = packet.channels;
            config.timeBaseNum = packet.timeBaseNum;
            config.timeBaseDen = packet.timeBaseDen;
            config.codecExtradata = packet.codecExtradata;
            if (!audioDecoder_.Initialize(config, outError)) {
                return false;
            }
        }

        if (!audioDecoder_.DecodePacket(packet.data.data(), packet.data.size(),
                                        packet.pts, packet.dts, outFrame, outError)) {
            return false;
        }
        if (outFrame.sampleCount > 0 && !outFrame.samples.empty()) {
            return true;
        }
    }
}

void VideoIngestPipeline::Close() {
    decoder_.Shutdown();
    audioDecoder_.Shutdown();
    demuxer_.Close();
    pendingPacket_.reset();
    channelId_.clear();
    opened_ = false;
}

} // namespace playlink::pipeline
