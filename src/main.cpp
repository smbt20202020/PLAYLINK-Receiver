#include "core/AccessControl.hpp"
#include "core/ChannelManager.hpp"
#include "core/SecretVault.hpp"

#include <iostream>
#include <string>

int main() {
    using namespace playlink::core;

    AccessControl access("Admin@2026");
    ChannelManager manager(access);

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
    if (manager.AddChannel(feed1, err)) {
        std::cerr << "[FAIL] Operator was able to add channel without Admin unlock." << std::endl;
        return 1;
    }

    if (!access.UnlockAdmin("Admin@2026")) {
        std::cerr << "[FAIL] Failed to unlock Admin session." << std::endl;
        return 1;
    }

    if (!manager.AddChannel(feed1, err)) {
        std::cerr << "[FAIL] Failed to add channel as Admin: " << err << std::endl;
        return 1;
    }

    std::string cipherHex;
    std::string plainOut;
    if (!SecretVault::ProtectString(feed1.connectionSecret, cipherHex, err) || cipherHex.empty()) {
        std::cerr << "[FAIL] ProtectString failed: " << err << std::endl;
        return 1;
    }
    if (!SecretVault::UnprotectString(cipherHex, plainOut, err) || plainOut != feed1.connectionSecret) {
        std::cerr << "[FAIL] UnprotectString mismatch: " << err << std::endl;
        return 1;
    }

    access.LockToOperator();
    if (!manager.StartChannel("ch-01", err)) {
        std::cerr << "[FAIL] StartChannel failed: " << err << std::endl;
        return 1;
    }

    auto views = manager.GetOperatorChannelViews();
    if (views.size() != 1 || views[0].displayName != "Live Studio Main") {
        std::cerr << "[FAIL] Operator view invalid." << std::endl;
        return 1;
    }

    std::cout << "PLAYLINK RECEIVER - Phase 1 Core & Security Verification Passed." << std::endl;
    std::cout << "Operator Feed Name: " << views[0].displayName
              << " | Output: " << views[0].activeOutputSummary << std::endl;
    return 0;
}
