#include "decode/FrameDecoder.hpp"

#include <cstring>

namespace playlink::decode {

bool FrameDecoder::Initialize(const DecoderConfig& config, std::string& outError) {
    outError.clear();
    if (config.width <= 0 || config.height <= 0) {
        outError = "Invalid frame dimensions for decoder.";
        stats_.lastError = outError;
        return false;
    }
    if (config.fpsNum <= 0 || config.fpsDen <= 0) {
        outError = "Invalid frame rate for decoder.";
        stats_.lastError = outError;
        return false;
    }

    config_ = config;
    stats_.initialized = true;
    stats_.hardwareAccelActive = config.preferHardwareAccel;
    stats_.packetsConsumed = 0;
    stats_.framesDecoded = 0;
    stats_.lastError.clear();
    return true;
}

bool FrameDecoder::DecodePacket(const uint8_t* packetData,
                                std::size_t packetSize,
                                uint64_t pts,
                                DecodedFrame& outFrame,
                                std::string& outError) {
    outError.clear();
    if (!stats_.initialized) {
        outError = "Decoder is not initialized.";
        stats_.lastError = outError;
        return false;
    }
    if (packetData == nullptr || packetSize == 0) {
        outError = "Cannot decode empty packet.";
        stats_.lastError = outError;
        return false;
    }

    ++stats_.packetsConsumed;

    // إطار تشغيلي مبدئي جاهز للربط المباشر مع FFmpeg/NVDEC في المرحلة التالية
    const std::size_t payloadSize = packetSize < 256 ? packetSize : 256;
    outFrame.pixels.resize(payloadSize);
    std::memcpy(outFrame.pixels.data(), packetData, payloadSize);
    outFrame.width = config_.width;
    outFrame.height = config_.height;
    outFrame.fpsNum = config_.fpsNum;
    outFrame.fpsDen = config_.fpsDen;
    outFrame.pts = pts;

    ++stats_.framesDecoded;
    return true;
}

void FrameDecoder::Shutdown() {
    stats_.initialized = false;
    stats_.hardwareAccelActive = false;
}

} // namespace playlink::decode
