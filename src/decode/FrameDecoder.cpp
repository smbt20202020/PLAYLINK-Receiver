#include "decode/FrameDecoder.hpp"
#include "decode/DecodedTimestamp.hpp"
#include "decode/VideoFrameValidation.hpp"

#include <cerrno>
#include <cstring>
#include <limits>
#include <utility>

#if defined(PLAYLINK_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libavutil/mathematics.h>
#include <libswscale/swscale.h>
}
#endif

namespace playlink::decode {

#if defined(PLAYLINK_HAS_FFMPEG)
namespace {
AVCodecID MapCodecId(CodecKind codec) {
    switch (codec) {
        case CodecKind::H264: return AV_CODEC_ID_H264;
        case CodecKind::HEVC: return AV_CODEC_ID_HEVC;
        default: return AV_CODEC_ID_NONE;
    }
}
}
#endif

FrameDecoder::~FrameDecoder() {
    Shutdown();
}

bool FrameDecoder::Initialize(const DecoderConfig& config, std::string& outError) {
    outError.clear();
    Shutdown();
    if (config.width <= 0 || config.height <= 0 || config.fpsNum <= 0 || config.fpsDen <= 0) {
        outError = "Invalid decoder dimensions or frame rate.";
        stats_.lastError = outError;
        return false;
    }
#if defined(PLAYLINK_HAS_FFMPEG)
    const AVCodecID codecId = MapCodecId(config.codec);
    if (codecId == AV_CODEC_ID_NONE) {
        outError = "Unsupported compressed video codec.";
        stats_.lastError = outError;
        return false;
    }
    const AVCodec* codec = avcodec_find_decoder(codecId);
    if (!codec) {
        outError = "FFmpeg decoder was not found.";
        stats_.lastError = outError;
        return false;
    }
    codecContext_ = avcodec_alloc_context3(codec);
    if (!codecContext_) {
        outError = "Could not allocate FFmpeg decoder context.";
        stats_.lastError = outError;
        return false;
    }
    codecContext_->width = config.width;
    codecContext_->height = config.height;
    if (!config.codecExtradata.empty()) {
        if (config.codecExtradata.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            outError = "Codec initialization data is too large.";
            Shutdown();
            stats_.lastError = outError;
            return false;
        }
        const auto extraSize = static_cast<int>(config.codecExtradata.size());
        codecContext_->extradata = static_cast<uint8_t*>(av_mallocz(
            static_cast<std::size_t>(extraSize) + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!codecContext_->extradata) {
            outError = "Could not allocate FFmpeg codec initialization data.";
            Shutdown();
            stats_.lastError = outError;
            return false;
        }
        std::memcpy(codecContext_->extradata, config.codecExtradata.data(), config.codecExtradata.size());
        codecContext_->extradata_size = extraSize;
    }
    const int timeBaseNum = config.timeBaseNum > 0 ? config.timeBaseNum : config.fpsDen;
    const int timeBaseDen = config.timeBaseDen > 0 ? config.timeBaseDen : config.fpsNum;
    codecContext_->pkt_timebase = AVRational{timeBaseNum, timeBaseDen};
    if (avcodec_open2(codecContext_, codec, nullptr) < 0) {
        outError = "Could not open FFmpeg decoder.";
        Shutdown();
        stats_.lastError = outError;
        return false;
    }
    frame_ = av_frame_alloc();
    if (!frame_) {
        outError = "Could not allocate FFmpeg frame.";
        Shutdown();
        stats_.lastError = outError;
        return false;
    }
#else
    (void)config;
    outError = "FFmpeg support is not enabled in this build.";
    stats_.lastError = outError;
    return false;
#endif
    config_ = config;
    stats_.initialized = true;
    stats_.hardwareAccelActive = false;
    stats_.packetsConsumed = 0;
    stats_.framesDecoded = 0;
    stats_.lastError.clear();
    return true;
}

bool FrameDecoder::DecodePacket(const uint8_t* packetData, std::size_t packetSize,
                                int64_t pts, int64_t dts, DecodedFrame& outFrame, std::string& outError) {
    outError.clear();
    if (!stats_.initialized) {
        outError = "Decoder is not initialized.";
        stats_.lastError = outError;
        return false;
    }
    if (!packetData || packetSize == 0 ||
        packetSize > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        outError = "Invalid compressed packet size.";
        stats_.lastError = outError;
        return false;
    }
#if defined(PLAYLINK_HAS_FFMPEG)
    // Preserve every frame emitted by the codec. Some codecs can produce
    // multiple frames from one packet, and send_packet may return EAGAIN
    // until previously available frames have been drained.
    const auto drainFrames = [&]() -> bool {
        for (;;) {
            const int receiveResult = avcodec_receive_frame(codecContext_, frame_);
            if (receiveResult == AVERROR(EAGAIN) || receiveResult == AVERROR_EOF) {
                return true;
            }
            if (receiveResult < 0) {
                outError = "FFmpeg failed while decoding a frame.";
                stats_.lastError = outError;
                return false;
            }

            const int width = frame_->width;
            const int height = frame_->height;
            // Validate untrusted stream dimensions before calculating BGRA
            // strides or allocating a potentially enormous preview buffer.
            std::size_t expectedBytes = 0;
            if (!GetBgraFrameSize(width, height, expectedBytes) ||
                av_image_check_size(static_cast<unsigned int>(width),
                                    static_cast<unsigned int>(height), 0, nullptr) < 0) {
                outError = "FFmpeg returned decoded frame dimensions outside the supported image limits.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }
            const int required = av_image_get_buffer_size(AV_PIX_FMT_BGRA, width, height, 1);
            if (required <= 0 || static_cast<std::size_t>(required) != expectedBytes) {
                outError = "FFmpeg could not calculate a safe BGRA frame buffer size.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }

            swsContext_ = sws_getCachedContext(swsContext_, width, height,
                static_cast<AVPixelFormat>(frame_->format), width, height, AV_PIX_FMT_BGRA,
                SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!swsContext_) {
                outError = "Could not create FFmpeg BGRA conversion context.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }

            // Apply the color matrix and range signalled by the decoded
            // stream. If metadata is unspecified, use the conventional SD
            // (BT.601) / HD (BT.709) fallback rather than relying on
            // libswscale's implicit defaults. RGB output is full-range.
            int colorSpace = SWS_CS_ITU709;
            switch (frame_->colorspace) {
                case AVCOL_SPC_BT470BG:
                case AVCOL_SPC_SMPTE170M:
                    colorSpace = SWS_CS_ITU601;
                    break;
                case AVCOL_SPC_BT2020_NCL:
                case AVCOL_SPC_BT2020_CL:
                    colorSpace = SWS_CS_BT2020;
                    break;
                case AVCOL_SPC_UNSPECIFIED:
                    colorSpace = height <= 576 ? SWS_CS_ITU601 : SWS_CS_ITU709;
                    break;
                default:
                    colorSpace = SWS_CS_ITU709;
                    break;
            }
            const int* colorCoefficients = sws_getCoefficients(colorSpace);
            const int sourceFullRange = frame_->color_range == AVCOL_RANGE_JPEG ? 1 : 0;
            if (!colorCoefficients ||
                sws_setColorspaceDetails(swsContext_, colorCoefficients,
                                         sourceFullRange, colorCoefficients, 1,
                                         0, 1 << 16, 1 << 16) < 0) {
                outError = "Could not apply the decoded video's color range and matrix.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }

            DecodedFrame decoded;
            decoded.pixels.resize(static_cast<std::size_t>(required));
            uint8_t* dstData[4] = {decoded.pixels.data(), nullptr, nullptr, nullptr};
            int dstLinesize[4] = {width * 4, 0, 0, 0};
            const int rows = sws_scale(swsContext_, frame_->data, frame_->linesize,
                                       0, height, dstData, dstLinesize);
            if (rows != height) {
                outError = "FFmpeg BGRA conversion returned an incomplete frame.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }

            decoded.width = width;
            decoded.height = height;
            decoded.fpsNum = config_.fpsNum;
            decoded.fpsDen = config_.fpsDen;
            const char* pixelFormatName = av_get_pix_fmt_name(
                static_cast<AVPixelFormat>(frame_->format));
            decoded.pixelFormatName = pixelFormatName ? pixelFormatName : "unknown";
            decoded.colorSpace = static_cast<int>(frame_->colorspace);
            decoded.colorRange = static_cast<int>(frame_->color_range);
            const int64_t decodedPts = ResolveDecodedTimestamp(
                frame_->best_effort_timestamp, frame_->pts);
            decoded.pts = decodedPts < 0 ? 0 : static_cast<uint64_t>(decodedPts);
            decoded.ptsSamples = decodedPts == AV_NOPTS_VALUE
                ? (std::numeric_limits<int64_t>::min)()
                : av_rescale_q(decodedPts, codecContext_->pkt_timebase, AVRational{1, 48000});
            // Bound delayed/multi-frame decoder output. A stalled consumer
            // must fail explicitly rather than grow memory without limit.
            constexpr std::size_t kMaxQueuedDecodedVideoFrames = 16;
            if (decodedFrames_.size() >= kMaxQueuedDecodedVideoFrames) {
                outError = "Video decoder output queue is full; video consumer is falling behind.";
                stats_.lastError = outError;
                av_frame_unref(frame_);
                return false;
            }
            decodedFrames_.push_back(std::move(decoded));
            ++stats_.framesDecoded;
            av_frame_unref(frame_);
        }
    };

    if (!drainFrames()) {
        return false;
    }

    AVPacket* packet = av_packet_alloc();
    if (!packet) {
        outError = "Could not allocate FFmpeg packet.";
        stats_.lastError = outError;
        return false;
    }
    if (av_new_packet(packet, static_cast<int>(packetSize)) < 0) {
        av_packet_free(&packet);
        outError = "Could not allocate FFmpeg packet payload.";
        stats_.lastError = outError;
        return false;
    }
    std::memcpy(packet->data, packetData, packetSize);
    packet->pts = pts;
    packet->dts = dts;

    int sendResult = avcodec_send_packet(codecContext_, packet);
    if (sendResult == AVERROR(EAGAIN)) {
        if (drainFrames()) {
            sendResult = avcodec_send_packet(codecContext_, packet);
        }
    }
    av_packet_free(&packet);
    if (sendResult < 0) {
        outError = "FFmpeg rejected the compressed packet.";
        stats_.lastError = outError;
        return false;
    }

    ++stats_.packetsConsumed;
    if (!drainFrames()) {
        return false;
    }

    if (decodedFrames_.empty()) {
        // The packet was accepted, but codecs may need additional packets
        // (for example, to complete a reference frame) before output exists.
        // Treat this as a successful decode step with no frame yet.
        outFrame = {};
        return true;
    }

    outFrame = std::move(decodedFrames_.front());
    decodedFrames_.pop_front();
    return true;
#else
    (void)packetData;
    (void)packetSize;
    (void)pts;
    (void)dts;
    (void)outFrame;
    outError = "FFmpeg support is not enabled in this build.";
    stats_.lastError = outError;
    return false;
#endif
}

void FrameDecoder::Shutdown() {
#if defined(PLAYLINK_HAS_FFMPEG)
    if (swsContext_) sws_freeContext(swsContext_);
    swsContext_ = nullptr;
    if (frame_) av_frame_free(&frame_);
    if (codecContext_) avcodec_free_context(&codecContext_);
#endif
    decodedFrames_.clear();
    stats_.initialized = false;
    stats_.hardwareAccelActive = false;
}

} // namespace playlink::decode
