#include "core/AccessControl.hpp"
#include "core/ChannelManager.hpp"
#include "core/SecretVault.hpp"
#include "ingest/SrtIngestEngine.hpp"

#include <iostream>
#include <string>

int main() {
    using namespace playlink::core;
    using namespace playlink::ingest;

    AccessControl access("Admin@2026");
    ChannelManager manager(access);

    if (!access.UnlockAdmin("Admin@2026")) {
        std::cerr << "[FAIL] Failed to unlock Admin session." << std::endl;
        return 1;
    }

    ChannelConfig feed1;
    feed1.id = "ch-01";
    feed1.displayName = "Live Studio Main";
    feed1.enabled = true;
    feed1.transportRole = TransportRole::Caller;
    feed1.endpointAddress = "198.51.100.25";
    feed1.endpointPort = 9998;
    feed1.connectionSecret = "stream-passphrase-key";
    feed1.selectedOutputType = "NDI + GPU Display";

    std::string err;
    if (!manager.AddChannel(feed1, err)) {
        std::cerr << "[FAIL] AddChannel failed: " << err << std::endl;
        return 1;
    }

    access.LockToOperator();

    SrtIngestEngine ingest(manager);
    SrtIngestConfig srtCfg;
    srtCfg.channelId = "ch-01";
    srtCfg.role = feed1.transportRole;
    srtCfg.host = feed1.endpointAddress;
    srtCfg.port = feed1.endpointPort;
    srtCfg.latencyMs = 120;
    srtCfg.passphrase = feed1.connectionSecret;
    srtCfg.reconnect.enabled = true;
    srtCfg.reconnect.baseDelayMs = 1000;
    srtCfg.reconnect.maxDelayMs = 8000;

    if (!ingest.StartStream(srtCfg, err)) {
        std::cerr << "[FAIL] StartStream failed: " << err << std::endl;
        return 1;
    }

    if (!ingest.HandleConnectionLost("ch-01", "Network timeout", err)) {
        std::cerr << "[FAIL] HandleConnectionLost failed: " << err << std::endl;
        return 1;
    }

    IngestStatus status;
    if (!ingest.GetStatus("ch-01", status) || status.reconnectAttempt != 1 || status.nextRetryDelayMs != 1000) {
        std::cerr << "[FAIL] Unexpected reconnect status after first drop." << std::endl;
        return 1;
    }

    if (!ingest.AdvanceReconnect("ch-01", false, err)) {
        std::cerr << "[FAIL] AdvanceReconnect failed: " << err << std::endl;
        return 1;
    }

    if (!ingest.GetStatus("ch-01", status) || status.reconnectAttempt != 2 || status.nextRetryDelayMs != 2000) {
        std::cerr << "[FAIL] Unexpected reconnect backoff on second attempt." << std::endl;
        return 1;
    }

    if (!ingest.AdvanceReconnect("ch-01", true, err)) {
        std::cerr << "[FAIL] Reconnect recovery failed: " << err << std::endl;
        return 1;
    }

    if (!ingest.GetStatus("ch-01", status) || !status.connected || status.reconnectAttempt != 0) {
        std::cerr << "[FAIL] Channel did not recover cleanly after reconnect." << std::endl;
        return 1;
    }

    std::cout << "PLAYLINK RECEIVER - Phase 2 Ingest & Auto-Reconnect Verification Passed." << std::endl;
    std::cout << "Channel: " << status.channelId << " | Status: " << status.lastMessage << std::endl;
    return 0;
}
