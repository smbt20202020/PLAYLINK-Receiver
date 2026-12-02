#pragma once

#include "decode/FrameDecoder.hpp"
#include "decode/AudioDecoder.hpp"
#include "pipeline/DecodedMediaQueue.hpp"
#include "ingest/MpegTsDemuxer.hpp"
#include "ingest/SrtIngestEngine.hpp"

#include <functional>
#include <deque>
#include <optional>
#include <string>

namespace playlink::pipeline {

// Connects an active SRT channel to MPEG-TS demuxing and FFmpeg video decode.
// Open/ReadFrame are worker-thread operations and must not run on the UI thread.
class VideoIngestPipeline {
public:
    explicit VideoIngestPipeline(ingest::SrtIngestEngine& ingestEngine);
    ~VideoIngestPipeline();

    VideoIngestPipeline(const VideoIngestPipeline&) = delete;
    VideoIngestPipeline& operator=(const VideoIngestPipeline&) = delete;

    bool Open(const std::string& channelId, std::string& outError,
              std::function<bool()> cancelCallback = {});
    bool ReadFrame(decode::DecodedFrame& outFrame, std::string& outError);
    // Returns decoded media in demux order. isAudio identifies which output is valid.
    bool ReadNextMediaFrame(decode::DecodedFrame& videoFrame,
                            decode::DecodedAudioFrame& audioFrame,
                            bool& isAudio, std::string& outError);
    bool ReadAudioFrame(decode::DecodedAudioFrame& outFrame, std::string& outError);
    void Close();
    bool IsOpen() const { return opened_; }
    bool HasAudioTrack() const { return demuxer_.HasAudioTrack(); }

private:
    ingest::SrtIngestEngine& ingestEngine_;
    ingest::MpegTsDemuxer demuxer_;
    decode::FrameDecoder decoder_;
    decode::AudioDecoder audioDecoder_;
    std::string channelId_;
    std::deque<ingest::DemuxedPacket> pendingPackets_;
    DecodedMediaQueue pendingDecodedFrames_;
    bool opened_ = false;
};

} // namespace playlink::pipeline
