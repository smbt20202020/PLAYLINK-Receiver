#include "core/AccessControl.hpp"
#include "core/ChannelManager.hpp"
#include "core/SecretVault.hpp"
#include "decode/FrameDecoder.hpp"
#include "ingest/SrtIngestEngine.hpp"
#include "output/OutputDevices.hpp"

#include <array>
#include <iostream>
#include <string>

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
    if (!gpuOut.Open("Main-Monitor-1", err) || !ndiOut.Open("PLAYLINK-CH01", err)) {
        std::cerr << "[FAIL] Output Open failed: " << err << std::endl;
        return 1;
    }

    const std::array<uint8_t, 16> samplePacket = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x2A,
        0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80
    };

    DecodedFrame frame;
    if (!decoder.DecodePacket(samplePacket.data(), samplePacket.size(), 1000, frame, err)) {
        std::cerr << "[FAIL] DecodePacket failed: " << err << std::endl;
        return 1;
    }

    const VideoFrameView frameView = frame.AsView();
    if (!gpuOut.SendFrame(frameView, err) || !ndiOut.SendFrame(frameView, err)) {
        std::cerr << "[FAIL] SendFrame failed: " << err << std::endl;
        return 1;
    }

    gpuOut.Close();
    ndiOut.Close();
    decoder.Shutdown();
    ingest.StopStream("ch-01", err);

    std::cout << "PLAYLINK RECEIVER - Phase 3 Decode & Output Verification Passed." << std::endl;
    std::cout << "Decoded frames: " << decoder.GetStats().framesDecoded
              << " | GPU frames sent: " << gpuOut.GetStats().framesSent
              << " | NDI frames sent: " << ndiOut.GetStats().framesSent << std::endl;
    return 0;
}
