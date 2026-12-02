#pragma once

#include "core/ChannelProfile.hpp"

#include <string>

namespace playlink::ingest {

struct ReconnectPolicy {
    bool enabled = true;
    int baseDelayMs = 1000;
    int maxDelayMs = 10000;
    int maxAttempts = 0; // 0 = محاولات غير محدودة
};

struct SrtIngestConfig {
    std::string channelId;
    playlink::core::TransportRole role = playlink::core::TransportRole::Caller;
    std::string host;
    int port = 9998;
    int latencyMs = 120;
    int recvTimeoutMs = 500;
    int connectTimeoutMs = 5000;
    int pbKeyLen = 16; // 0, 16, 24, 32
    std::string passphrase;
    std::string streamId;
    ReconnectPolicy reconnect;
};

enum class IngestEventType {
    Starting,
    Connected,
    Disconnected,
    ReconnectScheduled,
    ReconnectAttempt,
    Stopped,
    Failed
};

struct IngestStatus {
    std::string channelId;
    bool active = false;
    bool connected = false;
    bool nativeSrtEnabled = false;
    int reconnectAttempt = 0;
    int nextRetryDelayMs = 0;
    std::size_t totalBytesReceived = 0;
    std::string lastMessage;
};

} // namespace playlink::ingest
