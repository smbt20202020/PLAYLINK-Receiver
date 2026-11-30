#include "decode/FrameDecoder.hpp"

#include <cstring>

#if defined(PLAYLINK_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
}
#endif

namespace playlink::decode {

FrameDecoder::~FrameDecoder() {
Shutdown();
}

bool FrameDecoder::IsFFmpegCompiled() {
#if defined(PLAYLINK_HAS_FFMPEG)
return true;
#else
return false;
#endif
}

bool FrameDecoder::Initialize(const DecoderConfig& config, std::string& outError) {
outError.clear();
Shutdown();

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
stats_.ffmpegCompiled = IsFFmpegCompiled();
stats_.packetsConsumed = 0;
stats_.framesDecoded = 0;
stats_.lastError.clear();

#if defined(PLAYLINK_HAS_FFMPEG)
AVCodecID codecId = AV_CODEC_ID_H264;
if (config_.codec == CodecKind::Hevc) {
    codecId = AV_CODEC_ID_HEVC;
}

const AVCodec* codec = avcodec_find_decoder(codecId);
if (codec == nullptr) {
    outError = "Requested FFmpeg video decoder was not found.";
    stats_.lastError = outError;
    return false;
}

codecCtx_ = avcodec_alloc_context3(codec);
if (codecCtx_ == nullptr) {
    outError = "Failed to allocate AVCodecContext.";
    stats_.lastError = outError;
    return false;
}

codecCtx_->width = config_.width;
codecCtx_->height = config_.height;
codecCtx_->framerate = AVRational{config_.fpsNum, config_.fpsDen};
codecCtx_->thread_count = 0;

if (avcodec_open2(codecCtx_, codec, nullptr) < 0) {
    outError = "Failed to open FFmpeg codec context.";
    stats_.lastError = outError;
    Shutdown();
    return false;
}

packet_ = av_packet_alloc();
frame_ = av_frame_alloc();
if (packet_ == nullptr || frame_ == nullptr) {
    outError = "Failed to allocate AVPacket or AVFrame.";
    stats_.lastError = outError;
    Shutdown();
    return false;
}

stats_.initialized = true;
stats_.hardwareAccelActive = false;
return true;
#else
stats_.initialized = true;
stats_.hardwareAccelActive = config.preferHardwareAccel;
return true;
#endif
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

#if defined(PLAYLINK_HAS_FFMPEG)
av_packet_unref(packet_);
packet_->data = const_cast<uint8_t*>(packetData);
packet_->size = static_cast<int>(packetSize);
packet_->pts = static_cast<int64_t>(pts);

const int sendRet = avcodec_send_packet(codecCtx_, packet_);
if (sendRet < 0) {
    outError = "avcodec_send_packet failed.";
    stats_.lastError = outError;
    return false;
}

const int recvRet = avcodec_receive_frame(codecCtx_, frame_);
if (recvRet == AVERROR(EAGAIN) || recvRet == AVERROR_EOF) {
    return true;
}
if (recvRet < 0) {
    outError = "avcodec_receive_frame failed.";
    stats_.lastError = outError;
    return false;
}

const int outW = frame_->width > 0 ? frame_->width : config_.width;
const int outH = frame_->height > 0 ? frame_->height : config_.height;
const int bufSize = av_image_get_buffer_size(static_cast<AVPixelFormat>(frame_->format), outW, outH, 1);
if (bufSize > 0) {
    outFrame.pixels.resize(static_cast<std::size_t>(bufSize));
    av_image_copy_to_buffer(outFrame.pixels.data(),
                            bufSize,
                            frame_->data,
                            frame_->linesize,
                            static_cast<AVPixelFormat>(frame_->format),
                            outW,
                            outH,
                            1);
}

outFrame.width = outW;
outFrame.height = outH;
outFrame.fpsNum = config_.fpsNum;
outFrame.fpsDen = config_.fpsDen;
outFrame.pts = frame_->pts >= 0 ? static_cast<uint64_t>(frame_->pts) : pts;

av_frame_unref(frame_);
++stats_.framesDecoded;
return true;
#else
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
#endif
}

void FrameDecoder::Shutdown() {
#if defined(PLAYLINK_HAS_FFMPEG)
if (frame_ != nullptr) {
    av_frame_free(&frame_);
    frame_ = nullptr;
}
if (packet_ != nullptr) {
    av_packet_free(&packet_);
    packet_ = nullptr;
}
if (codecCtx_ != nullptr) {
    avcodec_free_context(&codecCtx_);
    codecCtx_ = nullptr;
}
#endif
stats_.initialized = false;
stats_.hardwareAccelActive = false;
}

} // namespace playlink::decode
