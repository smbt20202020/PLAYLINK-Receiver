#pragma once

#include "ingest/SrtIngestTypes.hpp"

namespace playlink::ingest {

// Validate user-supplied transport settings before any channel or socket state
// is created. This function is deliberately pure so edge cases can be tested
// without a live SRT peer.
inline bool ValidateSrtIngestConfig(const SrtIngestConfig& config,
                                    std::string& outError) {
    outError.clear();
    if (config.channelId.empty()) {
        outError = "Channel ID is required to start ingestion.";
        return false;
    }
    if (config.port <= 0 || config.port > 65535) {
        outError = "Invalid port number.";
        return false;
    }
    if (config.role == core::TransportRole::Caller && config.host.empty()) {
        outError = "Remote host is required in Caller mode.";
        return false;
    }
    if (config.reconnect.baseDelayMs < 0 || config.reconnect.maxDelayMs < 0 ||
        config.reconnect.maxAttempts < 0) {
        outError = "Reconnect delays and attempt limit cannot be negative.";
        return false;
    }
    if (config.latencyMs < 0 || config.recvTimeoutMs < 0 ||
        config.connectTimeoutMs <= 0) {
        outError = "SRT latency and receive timeout must not be negative, and connect timeout must be positive.";
        return false;
    }
    if (config.streamId.size() > 512) {
        outError = "SRT Stream ID cannot exceed 512 bytes.";
        return false;
    }
    if (!config.passphrase.empty()) {
        // libsrt passphrases are byte strings with a length of 10 through 79.
        if (config.passphrase.size() < 10 || config.passphrase.size() > 79) {
            outError = "SRT passphrase must contain between 10 and 79 bytes.";
            return false;
        }
        if (config.pbKeyLen != 16 && config.pbKeyLen != 24 &&
            config.pbKeyLen != 32) {
            outError = "SRT encryption key length must be 16, 24, or 32 bytes.";
            return false;
        }
    }
    return true;
}

} // namespace playlink::ingest
