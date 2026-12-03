#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#if defined(PLAYLINK_HAS_FFMPEG)
struct AVFormatContext;
struct AVIOContext;
struct AVPacket;
#endif

namespace playlink::ingest {

using TransportReadCallback = std::function<int(uint8_t*, int, std::string&)>;
using CancelCallback = std::function<bool()>;

struct DemuxedVideoPacket {
    std::vector<uint8_t> data;
    int streamIndex = -1;
    int width = 0;
    int height = 0;
    int codecId = 0;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    int timeBaseNum = 0;
    int timeBaseDen = 1;
    int fpsNum = 60;
    int fpsDen = 1;
    std::vector<uint8_t> codecExtradata;
};


struct DemuxedAudioPacket {
    std::vector<uint8_t> data;
    int streamIndex = -1;
    int codecId = 0;
    int sampleRate = 0;
    int channels = 0;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    int timeBaseNum = 0;
    int timeBaseDen = 1;
    std::vector<uint8_t> codecExtradata;
};

using DemuxedPacket = std::variant<DemuxedVideoPacket, DemuxedAudioPacket>;

class MpegTsDemuxer {
public:
    MpegTsDemuxer() = default;
    ~MpegTsDemuxer();
    MpegTsDemuxer(const MpegTsDemuxer&) = delete;
    MpegTsDemuxer& operator=(const MpegTsDemuxer&) = delete;

    bool Open(TransportReadCallback reader, std::string& outError,
              CancelCallback cancelCallback = {});
    // Reads exactly one recognized audio/video packet from the shared demuxer.
    // Call from one worker thread only; this preserves transport packet order.
    bool ReadNextPacket(DemuxedPacket& outPacket, std::string& outError);
    bool ReadNextVideoPacket(DemuxedVideoPacket& outPacket, std::string& outError);
    bool ReadNextAudioPacket(DemuxedAudioPacket& outPacket, std::string& outError);
    void Close();
    bool IsOpen() const { return opened_; }
    bool HasAudioTrack() const { return audioStreamIndex_ >= 0; }

private:
#if defined(PLAYLINK_HAS_FFMPEG)
    static int ReadCallback(void* opaque, uint8_t* buffer, int bufferSize);
    int ReadTransport(uint8_t* buffer, int bufferSize);
    bool CorrectPacketTimestamps(AVPacket* packet);
    struct TimestampTrackState {
        bool initialized = false;
        int64_t nextDtsUs = 0;
        int64_t dtsUs = 0;
        int64_t discontinuityOffsetUs = 0;
        int64_t ptsDiscontinuityOffsetUs = 0;
        bool hasPtsDtsOffset = false;
        int64_t lastPtsDtsOffsetUs = 0;
        unsigned int diagnosticPacketCount = 0;
    };
    std::unordered_map<int, TimestampTrackState> timestampTrackStates_;
    bool hasLastTimestampUs_ = false;
    int64_t lastTimestampUs_ = 0;
    AVFormatContext* formatContext_ = nullptr;
    AVIOContext* ioContext_ = nullptr;
    AVPacket* packet_ = nullptr;
#endif
    TransportReadCallback reader_;
    CancelCallback cancelCallback_;
    std::string callbackError_;
    int videoStreamIndex_ = -1;
    int audioStreamIndex_ = -1;
    std::deque<DemuxedVideoPacket> pendingVideoPackets_;
    std::deque<DemuxedAudioPacket> pendingAudioPackets_;
    bool opened_ = false;
    bool codecConfigDelivered_ = false;
    bool audioCodecConfigDelivered_ = false;
};

} // namespace playlink::ingest
