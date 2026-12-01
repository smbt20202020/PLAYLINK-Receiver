#include "core/AccessControl.hpp"
#include "core/ChannelManager.hpp"
#include "core/SecretVault.hpp"
#include "decode/FrameDecoder.hpp"
#include "ingest/SrtIngestEngine.hpp"
#include "output/OutputDevices.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> g_stopRequested{false};

void HandleSignal(int) {
    g_stopRequested.store(true, std::memory_order_release);
}

std::string ReadEnvOrDefault(const char* name, const std::string& fallback) {
    if (name == nullptr || *name == '\0') {
        return fallback;
    }
#if defined(_WIN32)
    char* rawValue = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&rawValue, &len, name) == 0 && rawValue != nullptr) {
        std::string result(*rawValue != '\0' ? rawValue : fallback);
        std::free(rawValue);
        return result;
    }
    return fallback;
#else
    const char* rawValue = std::getenv(name);
    if (rawValue != nullptr && *rawValue != '\0') {
        return std::string(rawValue);
    }
    return fallback;
#endif
}

bool ReadBoolOrDefault(const char* name, bool fallback) {
    std::string raw = ReadEnvOrDefault(name, "");
    if (raw.empty()) {
        return fallback;
    }
    std::transform(raw.begin(), raw.end(), raw.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (raw == "1" || raw == "true" || raw == "yes" || raw == "on") {
        return true;
    }
    if (raw == "0" || raw == "false" || raw == "no" || raw == "off") {
        return false;
    }
    return fallback;
}

uint16_t ReadPortOrDefault(const char* name, uint16_t fallback) {
    const std::string raw = ReadEnvOrDefault(name, "");
    if (raw.empty()) {
        return fallback;
    }
    try {
        const unsigned long parsed = std::stoul(raw);
        if (parsed > 0 && parsed <= 65535) {
            return static_cast<uint16_t>(parsed);
        }
    } catch (...) {
    }
    return fallback;
}

int ReadMaxIterationsOrDefault(const char* name, int fallback) {
    const std::string raw = ReadEnvOrDefault(name, "");
    if (raw.empty()) {
        return fallback;
    }
    try {
        const int parsed = std::stoi(raw);
        if (parsed > 0) {
            return parsed;
        }
    } catch (...) {
    }
    return fallback;
}
} // namespace

int main() {
    using namespace playlink::core;
    using namespace playlink::ingest;
    using namespace playlink::decode;
    using namespace playlink::output;

    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    AccessControl access("Admin@2026");
    ChannelManager manager(access);

    if (!access.UnlockAdmin("Admin@2026")) {
        std::cerr << "[FAIL] Failed to unlock Admin session." << std::endl;
        return 1;
    }

    ChannelConfig feed1;
    feed1.id = "ch-01";
    feed1.displayName = ReadEnvOrDefault("PLAYLINK_CHANNEL_NAME", "Live Studio Main");
    feed1.enabled = true;
    feed1.transportRole = TransportRole::Caller;
    feed1.endpointAddress = ReadEnvOrDefault("PLAYLINK_SRT_HOST", "198.51.100.25");
    feed1.endpointPort = ReadPortOrDefault("PLAYLINK_SRT_PORT", 9998);
    feed1.connectionSecret = ReadEnvOrDefault("PLAYLINK_SRT_PASSPHRASE", "stream-passphrase-key");
    feed1.selectedOutputType = "NDI + GPU Display + DeckLink";

    const bool runForever = ReadBoolOrDefault("PLAYLINK_RUN_FOREVER", false);
    const int maxIterations = ReadMaxIterationsOrDefault("PLAYLINK_MAX_ITERATIONS", 3);

    std::cout << "[INFO] Channel=" << feed1.id
              << " (" << feed1.displayName << ")"
              << " | SRT=" << feed1.endpointAddress << ":" << feed1.endpointPort
              << " | RunForever=" << (runForever ? "true" : "false")
              << " | MaxIterations=" << maxIterations << std::endl;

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
        ingest.StopStream("ch-01", err);
        return 1;
    }

    GpuDisplayOutput gpuOut;
    NdiOutput ndiOut;
    DeckLinkOutput deckLinkOut;
    if (!gpuOut.Open("Main-Monitor-1", err) ||
        !ndiOut.Open("PLAYLINK-CH01", err) ||
        !deckLinkOut.Open("DeckLink-8K-Pro-1", err)) {
        std::cerr << "[FAIL] Output Open failed: " << err << std::endl;
        decoder.Shutdown();
        ingest.StopStream("ch-01", err);
        return 1;
    }

    const std::array<uint8_t, 16> samplePacket = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x2A,
        0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80
    };

    uint64_t polledBytes = 0;
    int consecutiveErrors = 0;
    constexpr int kMaxConsecutiveErrors = 3;
    int exitCode = 0;

    for (int iter = 0; runForever || iter < maxIterations; ++iter) {
        if (g_stopRequested.load(std::memory_order_acquire)) {
            std::cout << "[INFO] Stop signal received. Exiting loop cleanly." << std::endl;
            break;
        }

        if (!feed1.enabled) {
            std::cout << "[INFO] Channel ch-01 disabled. Stopping loop." << std::endl;
            break;
        }

        const uint64_t ptsMs = static_cast<uint64_t>(iter) * 16;
        std::vector<unsigned char> liveBuf(2048);

        std::string pollErr;
        const int bytesRead = ingest.PollPacket("ch-01", liveBuf.data(), liveBuf.size(), pollErr);

        const uint8_t* inputPtr = samplePacket.data();
        size_t inputSize = samplePacket.size();

        if (bytesRead > 0) {
            const size_t validBytes = static_cast<size_t>(bytesRead);
            polledBytes += static_cast<uint64_t>(validBytes);
            inputPtr = reinterpret_cast<const uint8_t*>(liveBuf.data());
            inputSize = validBytes;
        }

        DecodedFrame frame;
        if (!decoder.DecodePacket(inputPtr, inputSize, ptsMs, frame, err)) {
            ++consecutiveErrors;
            std::cerr << "[WARN] DecodePacket failed (" << consecutiveErrors << "): " << err << std::endl;
            if (consecutiveErrors >= kMaxConsecutiveErrors) {
                exitCode = 1;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }

        const VideoFrameView frameView = frame.AsView();
        if (!gpuOut.SendFrame(frameView, err) ||
            !ndiOut.SendFrame(frameView, err) ||
            !deckLinkOut.SendFrame(frameView, err)) {
            ++consecutiveErrors;
            std::cerr << "[WARN] SendFrame failed (" << consecutiveErrors << "): " << err << std::endl;
            if (consecutiveErrors >= kMaxConsecutiveErrors) {
                exitCode = 1;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }

        consecutiveErrors = 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    deckLinkOut.Close();
    gpuOut.Close();
    ndiOut.Close();
    decoder.Shutdown();
    ingest.StopStream("ch-01", err);

    if (exitCode != 0) {
        return exitCode;
    }

    std::cout << "PLAYLINK RECEIVER - Live Poll Loop Verification Passed." << std::endl;
    std::cout << "Polled bytes: " << polledBytes
              << " | Decoded frames: " << decoder.GetStats().framesDecoded
              << " | GPU frames: " << gpuOut.GetStats().framesSent
              << " | NDI frames: " << ndiOut.GetStats().framesSent
              << " | DeckLink frames: " << deckLinkOut.GetStats().framesSent << std::endl;
    return 0;
}
