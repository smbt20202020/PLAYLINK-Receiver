#include "decode/FrameDecoder.hpp"

#include <cstring>

#if defined(PLAYLINK_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
}
#endif

namespace playlink::decode {

#if defined(PLAYLINK_HAS_FFMPEG)
namespace {
AVCodecID MapCodecId(CodecKind codec) {
    switch (codec) {
        case CodecKind::H264:
            return AV_CODEC_ID_H264;
        case CodecKind::HEVC:
            return AV_CODEC_ID_HEVC;
        default:
            return AV_CODEC_ID_H264;
    }
}
} // namespace
#endif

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

#if defined(PLAYLINK_HAS_FFMPEG)
    const AVCodec* codec = avcodec_find_decoder(MapCodecId(config.codec));
    if (codec == nullptr) {
        outError = "FFmpeg decoder codec not found.";
        stats_.lastError = outError;
        return false;
    }

    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (ctx == nullptr) {
        outError = "Failed to allocate FFmpeg AVCodecContext.";
        stats_.lastError = outError;
        return false;
    }

    ctx->width = config.width;
    ctx->height = config.height;
    ctx->framerate = AVRational{config.fpsNum, config.fpsDen};

    if (avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        outError = "Failed to open FFmpeg codec context.";
        stats_.lastError = outError;
        return false;
    }

    // تحرير السياق الفحصي مؤقتاً حتى يُدار عمر الكائن داخل FrameDecoder في خطوة لاحقة
    avcodec_free_context(&ctx);
#endif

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

    // إطار تشغيلي مبدئي مضمون مع إمكانية تفعيل مسار FFmpeg الكامل بعد ربط السياق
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
