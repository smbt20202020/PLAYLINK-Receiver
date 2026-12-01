#pragma once

#include "core/ChannelManager.hpp"
#include "ingest/SrtIngestTypes.hpp"

#include <cstddef>
#include <functional>
#include <string>

#if defined(PLAYLINK_HAS_SRT)
#include <srt/srt.h>
#endif

namespace playlink::ingest {

using IngestEventCallback = std::function<void(IngestEventType, const IngestStatus&)>;

class SrtIngestEngine {
public:
    explicit SrtIngestEngine(playlink::core::ChannelManager& channelManager);
    ~SrtIngestEngine();

    void SetEventCallback(IngestEventCallback callback);

    bool StartStream(const SrtIngestConfig& config, std::string& outError);
    bool StopStream(const std::string& channelId, std::string& outError);

    // Reads actual SRT transport data when PLAYLINK_HAS_SRT is enabled.
    int PollPacket(const std::string& channelId, unsigned char* buffer, std::size_t capacity, std::string& outError);

    bool HandleConnectionLost(const std::string& channelId, const std::string& reason, std::string& outError);
    bool AdvanceReconnect(const std::string& channelId, bool simulateSuccess, std::string& outError);

    bool GetStatus(const std::string& channelId, IngestStatus& outStatus) const;
    static bool IsNativeSrtCompiled();

private:
    bool OpenNativeSocket(std::string& outError);
    void CloseNativeSocket();
    int ComputeNextDelayMs(int attemptNumber) const;
    void EmitEvent(IngestEventType type, const IngestStatus& status);

    playlink::core::ChannelManager& channelManager_;
    IngestEventCallback callback_;
    SrtIngestConfig activeConfig_;
    IngestStatus status_;
    bool hasStream_ = false;
#if defined(PLAYLINK_HAS_SRT)
    SRTSOCKET socketHandle_ = SRT_INVALID_SOCK;
    SRTSOCKET listenerSocketHandle_ = SRT_INVALID_SOCK;
#else
    int socketHandle_ = -1;
    int listenerSocketHandle_ = -1;
#endif
    bool srtInitialized_ = false;
};

} // namespace playlink::ingest
