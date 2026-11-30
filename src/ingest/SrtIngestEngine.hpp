#pragma once

#include "core/ChannelManager.hpp"
#include "ingest/SrtIngestTypes.hpp"

#include <cstddef>
#include <functional>
#include <string>

namespace playlink::ingest {

using IngestEventCallback = std::function<void(IngestEventType, const IngestStatus&)>;

class SrtIngestEngine {
public:
    explicit SrtIngestEngine(playlink::core::ChannelManager& channelManager);
    ~SrtIngestEngine();

    void SetEventCallback(IngestEventCallback callback);

    bool StartStream(const SrtIngestConfig& config, std::string& outError);
    bool StopStream(const std::string& channelId, std::string& outError);

    // يقرأ حزمة بيانات فعلية من مقبس SRT عند تفعيل PLAYLINK_HAS_SRT
    int PollPacket(const std::string& channelId, unsigned char* buffer, std::size_t capacity, std::string& outError);

    // يحدّث حالة الاتصال أو يحسب محاولة إعادة الاتصال عند انقطاع البث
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
    int socketHandle_ = -1; // SRTSOCKET عند تفعيل PLAYLINK_HAS_SRT
    bool srtInitialized_ = false;
};

} // namespace playlink::ingest
