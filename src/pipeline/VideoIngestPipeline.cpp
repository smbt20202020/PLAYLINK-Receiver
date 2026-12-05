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

VideoIngestPipeline::VideoIngestPipeline(ingest::TransportReadCallback transportReader)
    : transportReader_(std::move(transportReader)) {}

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
    if (!transportReader_) {
        outError = "MPEG-TS transport reader callback is required.";
        return false;
    }
    if (!demuxer_.Open(transportReader_, outError, std::move(cancelCallback))) {
        Close();
        return false;
    }

    ingest::DemuxedVideoPacket firstPacket;
    bool foundVideo = false;
    while (!foundVideo) {
        ingest::DemuxedPacket packet;
        if (!demuxer_.ReadNextPacket(packet, outError)) {
            Close();
            return false;
        }
        if (auto* video = std::get_if<ingest::DemuxedVideoPacket>(&packet)) {
            firstPacket = std::move(*video);
            pendingPackets_.push_back(std::move(firstPacket));
            foundVideo = true;
        } else {
            pendingPackets_.push_back(std::move(packet));
        }
    }

    const auto& videoConfigPacket = std::get<ingest::DemuxedVideoPacket>(pendingPackets_.back());
    decode::DecoderConfig decoderConfig;
    decoderConfig.width = videoConfigPacket.width;
    decoderConfig.height = videoConfigPacket.height;
    decoderConfig.fpsNum = videoConfigPacket.fpsNum;
    decoderConfig.fpsDen = videoConfigPacket.fpsDen;
    decoderConfig.timeBaseNum = videoConfigPacket.timeBaseNum;
    decoderConfig.timeBaseDen = videoConfigPacket.timeBaseDen;
    decoderConfig.codecExtradata = videoConfigPacket.codecExtradata;

    switch (static_cast<AVCodecID>(videoConfigPacket.codecId)) {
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

    opened_ = true;
    return true;
#endif
}

bool VideoIngestPipeline::ReadNextMediaFrame(decode::DecodedFrame& videoFrame,
                                                       decode::DecodedAudioFrame& audioFrame,
                                                       bool& isAudio,
                                                       std::string& outError) {
    outError.clear();
    videoFrame = {};
    audioFrame = {};
    isAudio = false;
    if (!opened_) {
        outError = "Video ingest pipeline is not open.";
        return false;
    }

    for (;;) {
        // All output from the previous demux packet is collected into one
        // FIFO so multi-frame output cannot starve the other media track.
        if (pendingDecodedFrames_.TryPop(videoFrame, audioFrame, isAudio)) return true;

        ingest::DemuxedPacket packet;
        if (!pendingPackets_.empty()) {
            packet = std::move(pendingPackets_.front());
            pendingPackets_.pop_front();
        } else if (!demuxer_.ReadNextPacket(packet, outError)) {
            return false;
        }

        if (auto* video = std::get_if<ingest::DemuxedVideoPacket>(&packet)) {
            if (!decoder_.DecodePacket(video->data.data(), video->data.size(),
                                       video->pts, video->dts, videoFrame, outError)) return false;
            if (!pendingDecodedFrames_.PushVideo(std::move(videoFrame))) {
                outError = "Decoded video queue limit exceeded; reception was stopped to protect memory.";
                Close();
                return false;
            }
            while (decoder_.TryPopDecodedFrame(videoFrame)) {
                if (!pendingDecodedFrames_.PushVideo(std::move(videoFrame))) {
                    outError = "Decoded video queue limit exceeded; reception was stopped to protect memory.";
                    Close();
                    return false;
                }
            }
            if (pendingDecodedFrames_.TryPop(videoFrame, audioFrame, isAudio)) return true;
            continue;
        }

        auto& audio = std::get<ingest::DemuxedAudioPacket>(packet);
        if (!audioDecoder_.GetStats().initialized) {
            decode::AudioDecoderConfig config;
            config.codecId = audio.codecId;
            config.sampleRate = audio.sampleRate;
            config.channels = audio.channels;
            config.timeBaseNum = audio.timeBaseNum;
            config.timeBaseDen = audio.timeBaseDen;
            config.codecExtradata = audio.codecExtradata;
            if (!audioDecoder_.Initialize(config, outError)) return false;
        }
        if (!audioDecoder_.DecodePacket(audio.data.data(), audio.data.size(),
                                        audio.pts, audio.dts, audioFrame, outError)) return false;
        if (!pendingDecodedFrames_.PushAudio(std::move(audioFrame))) {
            outError = "Decoded audio queue limit exceeded; reception was stopped to protect memory.";
            Close();
            return false;
        }
        while (audioDecoder_.TryPopDecodedFrame(audioFrame)) {
            if (!pendingDecodedFrames_.PushAudio(std::move(audioFrame))) {
                outError = "Decoded audio queue limit exceeded; reception was stopped to protect memory.";
                Close();
                return false;
            }
        }
        if (pendingDecodedFrames_.TryPop(videoFrame, audioFrame, isAudio)) return true;
    }
}

bool VideoIngestPipeline::ReadFrame(decode::DecodedFrame& outFrame, std::string& outError) {
    decode::DecodedAudioFrame audio;
    bool isAudio = false;
    for (;;) {
        if (!ReadNextMediaFrame(outFrame, audio, isAudio, outError)) return false;
        if (!isAudio) return true;
    }
}

bool VideoIngestPipeline::ReadAudioFrame(decode::DecodedAudioFrame& outFrame, std::string& outError) {
    decode::DecodedFrame video;
    bool isAudio = false;
    for (;;) {
        if (!ReadNextMediaFrame(video, outFrame, isAudio, outError)) return false;
        if (isAudio) return true;
    }
}

void VideoIngestPipeline::Close() {
    decoder_.Shutdown();
    audioDecoder_.Shutdown();
    demuxer_.Close();
    pendingPackets_.clear();
    pendingDecodedFrames_.Clear();
    opened_ = false;
}

} // namespace playlink::pipeline
