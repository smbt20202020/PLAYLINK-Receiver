#include "ingest/SrtConfigValidation.hpp"

#include <iostream>
#include <string>

namespace {

bool ExpectValid(const char* name, const playlink::ingest::SrtIngestConfig& config) {
    std::string error;
    if (playlink::ingest::ValidateSrtIngestConfig(config, error)) return true;
    std::cerr << name << ": unexpectedly invalid: " << error << '\n';
    return false;
}

bool ExpectInvalid(const char* name, const playlink::ingest::SrtIngestConfig& config,
                   const std::string& expectedMessage) {
    std::string error;
    if (!playlink::ingest::ValidateSrtIngestConfig(config, error)) {
        if (error == expectedMessage) return true;
        std::cerr << name << ": unexpected error: " << error << '\n';
        return false;
    }
    std::cerr << name << ": unexpectedly valid\n";
    return false;
}

} // namespace

int main() {
    using namespace playlink;
    bool passed = true;
    ingest::SrtIngestConfig valid;
    valid.channelId = "playlink-live";
    valid.host = "127.0.0.1";

    passed = ExpectValid("valid caller", valid) && passed;

    auto config = valid;
    config.channelId.clear();
    passed = ExpectInvalid("empty channel", config,
        "Channel ID is required to start ingestion.") && passed;

    config = valid;
    config.port = 0;
    passed = ExpectInvalid("port zero", config, "Invalid port number.") && passed;
    config.port = 65536;
    passed = ExpectInvalid("port overflow", config, "Invalid port number.") && passed;

    config = valid;
    config.host.clear();
    passed = ExpectInvalid("caller without host", config,
        "Remote host is required in Caller mode.") && passed;
    config.role = core::TransportRole::Listener;
    passed = ExpectValid("listener wildcard host", config) && passed;

    config = valid;
    config.latencyMs = -1;
    passed = ExpectInvalid("negative latency", config,
        "SRT latency and receive timeout must not be negative, and connect timeout must be positive.") && passed;
    config = valid;
    config.recvTimeoutMs = -1;
    passed = ExpectInvalid("negative receive timeout", config,
        "SRT latency and receive timeout must not be negative, and connect timeout must be positive.") && passed;
    config = valid;
    config.connectTimeoutMs = 0;
    passed = ExpectInvalid("zero connect timeout", config,
        "SRT latency and receive timeout must not be negative, and connect timeout must be positive.") && passed;

    config = valid;
    config.reconnect.baseDelayMs = -1;
    passed = ExpectInvalid("negative reconnect base delay", config,
        "Reconnect delays and attempt limit cannot be negative.") && passed;
    config = valid;
    config.reconnect.maxDelayMs = -1;
    passed = ExpectInvalid("negative reconnect maximum delay", config,
        "Reconnect delays and attempt limit cannot be negative.") && passed;
    config = valid;
    config.reconnect.maxAttempts = -1;
    passed = ExpectInvalid("negative reconnect attempt limit", config,
        "Reconnect delays and attempt limit cannot be negative.") && passed;
    config = valid;
    config.streamId.assign(513, 'x');
    passed = ExpectInvalid("oversized stream ID", config,
        "SRT Stream ID cannot exceed 512 bytes.") && passed;

    config = valid;
    config.passphrase = "short";
    passed = ExpectInvalid("short passphrase", config,
        "SRT passphrase must contain between 10 and 79 bytes.") && passed;
    config.passphrase.assign(80, 'x');
    passed = ExpectInvalid("long passphrase", config,
        "SRT passphrase must contain between 10 and 79 bytes.") && passed;

    config = valid;
    config.passphrase = "0123456789";
    config.pbKeyLen = 15;
    passed = ExpectInvalid("invalid key length", config,
        "SRT encryption key length must be 16, 24, or 32 bytes.") && passed;
    config.pbKeyLen = 16;
    passed = ExpectValid("valid encrypted caller", config) && passed;

    config = valid;
    config.passphrase.clear();
    config.pbKeyLen = 0;
    passed = ExpectValid("unencrypted caller ignores key length", config) && passed;

    if (!passed) return 1;
    std::cout << "SRT configuration validation tests passed.\n";
    return 0;
}
