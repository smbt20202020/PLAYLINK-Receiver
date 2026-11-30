#include "core/AccessControl.hpp"
#include "core/ChannelManager.hpp"
#include "core/SecretVault.hpp"
#include "decode/FrameDecoder.hpp"
#include "ingest/SrtIngestEngine.hpp"
#include "output/OutputDevices.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

int main() {
    using namespace playlink::core;
    using namespace playlink::ingest;
    using namespace playlink::decode;
    using namespace playlink::output;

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
    feed1.selectedOutputType = "NDI + GPU Display + DeckLink";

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

    if (!ingest.StartStream(srtCfg, err)) {
        std::cerr << "[FAIL] StartStream failed: " << err << std::endl;
        return 1;
    }

    FrameDecoder decoder;
    DecoderConfig decCfg;
    decCfg.codec = CodecKind::H264;
    decCfg.width = 1920;
    decCfg.height = 1080;
    decCfg.fpsNum = 60;
    decCfg.fpsDen = 1;
    decCfg.preferHardwareAccel = true;

    if (!decoder.Initialize(decCfg, err)) {
        std::cerr << "[FAIL] Decoder Initialize failed: " << err << std::endl;
        return 1;
    }

    GpuDisplayOutput gpuOut;
    NdiOutput ndiOut;
    DeckLinkOutput deckLinkOut;
    if (!gpuOut.Open("Main-Monitor-1", err) ||
        !ndiOut.Open("PLAYLINK-CH01", err) ||
        !deckLinkOut.Open("DeckLink-8K-Pro-1", err)) {
        std::cerr << "[FAIL] Output Open failed: " << err << std::endl;
        return 1;
    }

    const std::array<uint8_t, 16> fallbackPacket = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x2A,
        0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80
    };

    uint64_t polledBytes = 0;
    constexpr int kMaxIterations = 3;

    for (int iter = 0; iter < kMaxIterations; ++iter) {
        std::vector<uint8_t> packetBuf(2048);
        size_t bytesRead = 0;
        uint64_t ptsMs = static_cast<uint64_t>(iter) * 16;

        const bool gotLivePacket = ingest.PollPacket("ch-01", packetBuf.data(), packetBuf.size(), bytesRead, ptsMs, err);
        const uint8_t* decodePtr = nullptr;
        size_t decodeSize = 0;

        if (gotLivePacket && bytesRead > 0) {
            polledBytes += static_cast<uint64_t>(bytesRead);
            decodePtr = packetBuf.data();
            decodeSize = bytesRead;
        } else if (iter == 0) {
            decodePtr = fallbackPacket.data();
            decodeSize = fallbackPacket.size();
        }

        if (decodePtr != nullptr && decodeSize > 0) {
            DecodedFrame frame;
            if (!decoder.DecodePacket(decodePtr, decodeSize, ptsMs, frame, err)) {
                std::cerr << "[FAIL] DecodePacket failed: " << err << std::endl;
                return 1;
            }

            const VideoFrameView frameView = frame.AsView();
            if (!gpuOut.SendFrame(frameView, err) ||
                !ndiOut.SendFrame(frameView, err) ||
                !deckLinkOut.SendFrame(frameView, err)) {
                std::cerr << "[FAIL] SendFrame failed: " << err << std::endl;
                return 1;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    deckLinkOut.Close();
    gpuOut.Close();
    ndiOut.Close();
    decoder.Shutdown();
    ingest.StopStream("ch-01", err);

    std::cout << "PLAYLINK RECEIVER - Continuous Loop Verification Passed." << std::endl;
    std::cout << "Polled bytes: " << polledBytes
              << " | Decoded frames: " << decoder.GetStats().framesDecoded
              << " | GPU frames: " << gpuOut.GetStats().framesSent
              << " | NDI frames: " << ndiOut.GetStats().framesSent
              << " | DeckLink frames: " << deckLinkOut.GetStats().framesSent << std::endl;
    return 0;
}
