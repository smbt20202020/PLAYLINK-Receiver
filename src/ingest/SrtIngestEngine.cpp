#include "ingest/SrtIngestEngine.hpp"

#include <algorithm>

namespace playlink::ingest {

SrtIngestEngine::SrtIngestEngine(playlink::core::ChannelManager& channelManager)
    : channelManager_(channelManager) {}

void SrtIngestEngine::SetEventCallback(IngestEventCallback callback) {
    callback_ = std::move(callback);
}

bool SrtIngestEngine::StartStream(const SrtIngestConfig& config, std::string& outError) {
    outError.clear();
    if (config.channelId.empty()) {
        outError = "Channel ID is required to start ingestion.";
        return false;
    }
    if (config.port <= 0 || config.port > 65535) {
        outError = "Invalid port number.";
        return false;
    }
    if (config.role == playlink::core::TransportRole::Caller && config.host.empty()) {
        outError = "Remote host is required in Caller mode.";
        return false;
    }

    if (!channelManager_.StartChannel(config.channelId, outError)) {
        return false;
    }

    activeConfig_ = config;
    hasStream_ = true;

    status_.channelId = config.channelId;
    status_.active = true;
    status_.connected = true;
    status_.reconnectAttempt = 0;
    status_.nextRetryDelayMs = 0;
    status_.lastMessage = "Stream active";

    channelManager_.SetChannelConnected(config.channelId, true);
    EmitEvent(IngestEventType::Connected, status_);
    return true;
}

bool StopStream(const std::string& channelId, std::string& outError);

bool SrtIngestEngine::StopStream(const std::string& channelId, std::string& outError) {
    outError.clear();
    if (!hasStream_ || status_.channelId != channelId) {
        outError = "Active stream not found for channel.";
        return false;
    }

    if (!channelManager_.StopChannel(channelId, outError)) {
        return false;
    }

    status_.active = false;
    status_.connected = false;
    status_.reconnectAttempt = 0;
    status_.nextRetryDelayMs = 0;
    status_.lastMessage = "Stream stopped";
    hasStream_ = false;

    EmitEvent(IngestEventType::Stopped, status_);
    return true;
}

bool SrtIngestEngine::HandleConnectionLost(const std::string& channelId, const std::string& reason, std::string& outError) {
    outError.clear();
    if (!hasStream_ || status_.channelId != channelId) {
        outError = "Stream is not running for this channel.";
        return false;
    }

    status_.connected = false;
    channelManager_.SetChannelConnected(channelId, false);
    channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Reconnecting);
    EmitEvent(IngestEventType::Disconnected, status_);

    if (!activeConfig_.reconnect.enabled) {
        status_.active = false;
        status_.lastMessage = reason.empty() ? "Connection lost" : reason;
        channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Error);
        EmitEvent(IngestEventType::Failed, status_);
        return true;
    }

    if (activeConfig_.reconnect.maxAttempts > 0 &&
        status_.reconnectAttempt >= activeConfig_.reconnect.maxAttempts) {
        status_.active = false;
        status_.lastMessage = "Max reconnect attempts reached";
        channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Error);
        EmitEvent(IngestEventType::Failed, status_);
        return true;
    }

    status_.reconnectAttempt += 1;
    status_.nextRetryDelayMs = ComputeNextDelayMs(status_.reconnectAttempt);
    status_.lastMessage = reason.empty() ? "Reconnecting..." : reason;
    EmitEvent(IngestEventType::ReconnectScheduled, status_);
    return true;
}

bool SrtIngestEngine::AdvanceReconnect(const std::string& channelId, bool simulateSuccess, std::string& outError) {
    outError.clear();
    if (!hasStream_ || status_.channelId != channelId) {
        outError = "Stream not found for reconnect advance.";
        return false;
    }

    EmitEvent(IngestEventType::ReconnectAttempt, status_);

    if (simulateSuccess) {
        status_.connected = true;
        status_.reconnectAttempt = 0;
        status_.nextRetryDelayMs = 0;
        status_.lastMessage = "Reconnected";
        channelManager_.SetChannelConnected(channelId, true);
        channelManager_.SetChannelState(channelId, playlink::core::ChannelRunState::Running);
        EmitEvent(IngestEventType::Connected, status_);
        return true;
    }

    return HandleConnectionLost(channelId, "Reconnect attempt failed", outError);
}

bool SrtIngestEngine::GetStatus(const std::string& channelId, IngestStatus& outStatus) const {
    if (!hasStream_ || status_.channelId != channelId) {
        return false;
    }
    outStatus = status_;
    return true;
}

int SrtIngestEngine::ComputeNextDelayMs(int attemptNumber) const {
    int base = std::max(100, activeConfig_.reconnect.baseDelayMs);
    int cap = std::max(base, activeConfig_.reconnect.maxDelayMs);
    long long delay = static_cast<long long>(base);
    for (int i = 1; i < attemptNumber; ++i) {
        if (delay >= cap) {
            return cap;
        }
        delay *= 2;
    }
    return static_cast<int>(std::min<long long>(delay, cap));
}

void SrtIngestEngine::EmitEvent(IngestEventType type, const IngestStatus& status) {
    if (callback_) {
        callback_(type, status);
    }
}

} // namespace playlink::ingest
