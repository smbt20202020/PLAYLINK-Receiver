#include "ingest/MpegTsDemuxer.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>
#include <thread>
#include <chrono>
#include <utility>

#if defined(PLAYLINK_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
}
#endif

namespace playlink::ingest {
#if defined(PLAYLINK_HAS_FFMPEG)
namespace {

// MPEG-TS packets are normally small. Reject malformed or hostile packet
// sizes before allocating/copying payloads from an untrusted network stream.
constexpr int kMaximumCompressedPacketBytes = 64 * 1024 * 1024;

bool IsUsablePacket(const AVPacket* packet) {
    return packet != nullptr && packet->data != nullptr && packet->size > 0 &&
           packet->size <= kMaximumCompressedPacketBytes;
}

} // namespace
#endif

MpegTsDemuxer::~MpegTsDemuxer() {
    Close();
}

bool MpegTsDemuxer::Open(TransportReadCallback reader, std::string& outError,
                          CancelCallback cancelCallback) {
    outError.clear();
    Close();
    if (!reader) {
        outError = "MPEG-TS transport reader callback is required.";
        return false;
    }
#if defined(PLAYLINK_HAS_FFMPEG)
    reader_ = std::move(reader);
    cancelCallback_ = std::move(cancelCallback);
    constexpr int ioBufferSize = 32768;
    auto* ioBuffer = static_cast<uint8_t*>(av_malloc(ioBufferSize));
    if (!ioBuffer) {
        outError = "Could not allocate FFmpeg transport buffer.";
        Close();
        return false;
    }

    ioContext_ = avio_alloc_context(ioBuffer, ioBufferSize, 0, this,
                                    &MpegTsDemuxer::ReadCallback, nullptr, nullptr);
    if (!ioContext_) {
        av_free(ioBuffer);
        outError = "Could not create FFmpeg custom I/O context.";
        Close();
        return false;
    }
    ioContext_->seekable = 0;

    formatContext_ = avformat_alloc_context();
    if (!formatContext_) {
        outError = "Could not allocate FFmpeg demuxer context.";
        Close();
        return false;
    }
    formatContext_->pb = ioContext_;
    formatContext_->flags |= AVFMT_FLAG_CUSTOM_IO;

    const AVInputFormat* inputFormat = av_find_input_format("mpegts");
    if (!inputFormat) {
        outError = "FFmpeg MPEG-TS demuxer is unavailable.";
        Close();
        return false;
    }

    const int openResult = avformat_open_input(&formatContext_, nullptr, inputFormat, nullptr);
    if (openResult < 0) {
        char errorBuffer[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(openResult, errorBuffer, sizeof(errorBuffer));
        outError = callbackError_.empty()
            ? std::string("Could not open MPEG-TS stream: ") + errorBuffer
            : callbackError_;
        Close();
        return false;
    }

    const int infoResult = avformat_find_stream_info(formatContext_, nullptr);
    if (infoResult < 0) {
        char errorBuffer[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(infoResult, errorBuffer, sizeof(errorBuffer));
        outError = callbackError_.empty()
            ? std::string("Could not read MPEG-TS stream information: ") + errorBuffer
            : callbackError_;
        Close();
        return false;
    }

    for (unsigned int i = 0; i < formatContext_->nb_streams; ++i) {
        const auto mediaType = formatContext_->streams[i]->codecpar->codec_type;
        if (mediaType == AVMEDIA_TYPE_VIDEO && videoStreamIndex_ < 0) {
            videoStreamIndex_ = static_cast<int>(i);
        } else if (mediaType == AVMEDIA_TYPE_AUDIO && audioStreamIndex_ < 0) {
            audioStreamIndex_ = static_cast<int>(i);
        }
    }
    if (videoStreamIndex_ < 0) {
        outError = "The MPEG-TS stream does not contain a video track.";
        Close();
        return false;
    }

    packet_ = av_packet_alloc();
    if (!packet_) {
        outError = "Could not allocate FFmpeg demux packet.";
        Close();
        return false;
    }
    opened_ = true;
    return true;
#else
    (void)reader;
    outError = "FFmpeg support is not enabled; MPEG-TS demuxing is unavailable.";
    return false;
#endif
}


bool MpegTsDemuxer::ReadNextPacket(DemuxedPacket& outPacket, std::string& outError) {
    outError.clear();
    outPacket = DemuxedVideoPacket{};
#if defined(PLAYLINK_HAS_FFMPEG)
    if (!opened_ || !formatContext_ || !packet_) {
        outError = "MPEG-TS demuxer is not open.";
        return false;
    }

    for (;;) {
        const int result = av_read_frame(formatContext_, packet_);
        if (result < 0) {
            if (!callbackError_.empty()) outError = callbackError_;
            else if (result == AVERROR(EAGAIN)) outError = "No SRT transport data is available yet.";
            else if (result == AVERROR_EOF) outError = "The MPEG-TS input has ended.";
            else {
                char errorBuffer[AV_ERROR_MAX_STRING_SIZE]{};
                av_strerror(result, errorBuffer, sizeof(errorBuffer));
                outError = std::string("MPEG-TS demux error: ") + errorBuffer;
            }
            return false;
        }

        const int streamIndex = packet_->stream_index;
        if (streamIndex != videoStreamIndex_ && streamIndex != audioStreamIndex_) {
            av_packet_unref(packet_);
            continue;
        }
        if (!IsUsablePacket(packet_)) {
            av_packet_unref(packet_);
            outError = streamIndex == videoStreamIndex_
                ? "MPEG-TS video packet has an invalid or excessive payload size."
                : "MPEG-TS audio packet has an invalid or excessive payload size.";
            return false;
        }

        const AVStream* stream = formatContext_->streams[streamIndex];
        const AVCodecParameters* parameters = stream->codecpar;
        if (streamIndex == videoStreamIndex_) {
            DemuxedVideoPacket video;
            video.data.assign(packet_->data, packet_->data + packet_->size);
            video.streamIndex = streamIndex;
            video.width = parameters->width;
            video.height = parameters->height;
            video.codecId = parameters->codec_id;
            video.pts = packet_->pts;
            video.dts = packet_->dts;
            video.duration = packet_->duration;
            video.timeBaseNum = stream->time_base.num;
            video.timeBaseDen = stream->time_base.den;
            const AVRational frameRate = stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0
                ? stream->avg_frame_rate : stream->r_frame_rate;
            if (frameRate.num > 0 && frameRate.den > 0) {
                video.fpsNum = frameRate.num;
                video.fpsDen = frameRate.den;
            }
            if (!codecConfigDelivered_ && parameters->extradata && parameters->extradata_size > 0) {
                video.codecExtradata.assign(parameters->extradata,
                    parameters->extradata + parameters->extradata_size);
                codecConfigDelivered_ = true;
            }
            outPacket = std::move(video);
        } else {
            DemuxedAudioPacket audio;
            audio.data.assign(packet_->data, packet_->data + packet_->size);
            audio.streamIndex = streamIndex;
            audio.codecId = parameters->codec_id;
            audio.sampleRate = parameters->sample_rate;
            audio.channels = parameters->ch_layout.nb_channels;
            audio.pts = packet_->pts;
            audio.dts = packet_->dts;
            audio.duration = packet_->duration;
            audio.timeBaseNum = stream->time_base.num;
            audio.timeBaseDen = stream->time_base.den;
            if (!audioCodecConfigDelivered_ && parameters->extradata && parameters->extradata_size > 0) {
                audio.codecExtradata.assign(parameters->extradata,
                    parameters->extradata + parameters->extradata_size);
                audioCodecConfigDelivered_ = true;
            }
            outPacket = std::move(audio);
        }
        av_packet_unref(packet_);
        return true;
    }
#else
    outError = "FFmpeg support is not enabled; MPEG-TS demuxing is unavailable.";
    return false;
#endif
}

bool MpegTsDemuxer::ReadNextVideoPacket(DemuxedVideoPacket& outPacket, std::string& outError) {
    outError.clear();
    outPacket = {};
#if defined(PLAYLINK_HAS_FFMPEG)
    if (!opened_ || !formatContext_ || !packet_) {
        outError = "MPEG-TS demuxer is not open.";
        return false;
    }
    if (!pendingVideoPackets_.empty()) {
        outPacket = std::move(pendingVideoPackets_.front());
        pendingVideoPackets_.pop_front();
        return true;
    }

    for (;;) {
        const int result = av_read_frame(formatContext_, packet_);
        if (result < 0) {
            if (!callbackError_.empty()) outError = callbackError_;
            else if (result == AVERROR(EAGAIN)) outError = "No SRT transport data is available yet.";
            else if (result == AVERROR_EOF) outError = "The MPEG-TS input has ended.";
            else {
                char errorBuffer[AV_ERROR_MAX_STRING_SIZE]{};
                av_strerror(result, errorBuffer, sizeof(errorBuffer));
                outError = std::string("MPEG-TS demux error: ") + errorBuffer;
            }
            return false;
        }

        if (packet_->stream_index == videoStreamIndex_) {
            const AVStream* stream = formatContext_->streams[videoStreamIndex_];
            const AVCodecParameters* parameters = stream->codecpar;
            if (!IsUsablePacket(packet_)) {
                av_packet_unref(packet_);
                outError = "MPEG-TS video packet has an invalid or excessive payload size.";
                return false;
            }
            outPacket.data.assign(packet_->data, packet_->data + packet_->size);
            outPacket.streamIndex = packet_->stream_index;
            outPacket.width = parameters->width;
            outPacket.height = parameters->height;
            outPacket.codecId = parameters->codec_id;
            outPacket.pts = packet_->pts;
            outPacket.dts = packet_->dts;
            outPacket.duration = packet_->duration;
            outPacket.timeBaseNum = stream->time_base.num;
            outPacket.timeBaseDen = stream->time_base.den;
            const AVRational frameRate = stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0
                ? stream->avg_frame_rate : stream->r_frame_rate;
            if (frameRate.num > 0 && frameRate.den > 0) {
                outPacket.fpsNum = frameRate.num;
                outPacket.fpsDen = frameRate.den;
            }
            if (!codecConfigDelivered_ && parameters->extradata && parameters->extradata_size > 0) {
                outPacket.codecExtradata.assign(parameters->extradata,
                    parameters->extradata + parameters->extradata_size);
                codecConfigDelivered_ = true;
            }
            av_packet_unref(packet_);
            return true;
        }

        if (packet_->stream_index == audioStreamIndex_ && audioStreamIndex_ >= 0) {
            const AVStream* stream = formatContext_->streams[audioStreamIndex_];
            const AVCodecParameters* parameters = stream->codecpar;
            DemuxedAudioPacket audio;
            if (!IsUsablePacket(packet_)) {
                av_packet_unref(packet_);
                outError = "MPEG-TS audio packet has an invalid or excessive payload size.";
                return false;
            }
            audio.data.assign(packet_->data, packet_->data + packet_->size);
            audio.streamIndex = packet_->stream_index;
            audio.codecId = parameters->codec_id;
            audio.sampleRate = parameters->sample_rate;
            audio.channels = parameters->ch_layout.nb_channels;
            audio.pts = packet_->pts;
            audio.dts = packet_->dts;
            audio.duration = packet_->duration;
            audio.timeBaseNum = stream->time_base.num;
            audio.timeBaseDen = stream->time_base.den;
            if (!audioCodecConfigDelivered_ && parameters->extradata && parameters->extradata_size > 0) {
                audio.codecExtradata.assign(parameters->extradata,
                    parameters->extradata + parameters->extradata_size);
                audioCodecConfigDelivered_ = true;
            }
            if (pendingAudioPackets_.size() >= 64) pendingAudioPackets_.pop_front();
            pendingAudioPackets_.push_back(std::move(audio));
        }
        av_packet_unref(packet_);
    }
#else
    (void)outPacket;
    outError = "FFmpeg support is not enabled in this build.";
    return false;
#endif
}

bool MpegTsDemuxer::ReadNextAudioPacket(DemuxedAudioPacket& outPacket, std::string& outError) {
    outError.clear();
    outPacket = {};
#if defined(PLAYLINK_HAS_FFMPEG)
    if (!opened_ || !formatContext_ || !packet_) {
        outError = "MPEG-TS demuxer is not open.";
        return false;
    }
    if (audioStreamIndex_ < 0) {
        outError = "The MPEG-TS stream does not contain an audio track.";
        return false;
    }
    if (!pendingAudioPackets_.empty()) {
        outPacket = std::move(pendingAudioPackets_.front());
        pendingAudioPackets_.pop_front();
        return true;
    }

    for (;;) {
        const int result = av_read_frame(formatContext_, packet_);
        if (result < 0) {
            if (!callbackError_.empty()) outError = callbackError_;
            else if (result == AVERROR(EAGAIN)) outError = "No SRT transport data is available yet.";
            else if (result == AVERROR_EOF) outError = "The MPEG-TS input has ended.";
            else {
                char errorBuffer[AV_ERROR_MAX_STRING_SIZE]{};
                av_strerror(result, errorBuffer, sizeof(errorBuffer));
                outError = std::string("MPEG-TS demux error: ") + errorBuffer;
            }
            return false;
        }

        if (packet_->stream_index == audioStreamIndex_) {
            if (!IsUsablePacket(packet_)) {
                av_packet_unref(packet_);
                outError = "MPEG-TS audio packet has an invalid or excessive payload size.";
                return false;
            }
            const AVStream* stream = formatContext_->streams[audioStreamIndex_];
            const AVCodecParameters* parameters = stream->codecpar;
            outPacket.data.assign(packet_->data, packet_->data + packet_->size);
            outPacket.streamIndex = packet_->stream_index;
            outPacket.codecId = parameters->codec_id;
            outPacket.sampleRate = parameters->sample_rate;
            outPacket.channels = parameters->ch_layout.nb_channels;
            outPacket.pts = packet_->pts;
            outPacket.dts = packet_->dts;
            outPacket.duration = packet_->duration;
            outPacket.timeBaseNum = stream->time_base.num;
            outPacket.timeBaseDen = stream->time_base.den;
            if (!audioCodecConfigDelivered_ && parameters->extradata && parameters->extradata_size > 0) {
                outPacket.codecExtradata.assign(parameters->extradata,
                    parameters->extradata + parameters->extradata_size);
                audioCodecConfigDelivered_ = true;
            }
            av_packet_unref(packet_);
            return true;
        }

        if (packet_->stream_index == videoStreamIndex_) {
            if (!IsUsablePacket(packet_)) {
                av_packet_unref(packet_);
                outError = "MPEG-TS video packet has an invalid or excessive payload size.";
                return false;
            }
            const AVStream* stream = formatContext_->streams[videoStreamIndex_];
            const AVCodecParameters* parameters = stream->codecpar;
            DemuxedVideoPacket video;
            video.data.assign(packet_->data, packet_->data + packet_->size);
            video.streamIndex = packet_->stream_index;
            video.width = parameters->width;
            video.height = parameters->height;
            video.codecId = parameters->codec_id;
            video.pts = packet_->pts;
            video.dts = packet_->dts;
            video.duration = packet_->duration;
            video.timeBaseNum = stream->time_base.num;
            video.timeBaseDen = stream->time_base.den;
            const AVRational frameRate = stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0
                ? stream->avg_frame_rate : stream->r_frame_rate;
            if (frameRate.num > 0 && frameRate.den > 0) {
                video.fpsNum = frameRate.num;
                video.fpsDen = frameRate.den;
            }
            if (!codecConfigDelivered_ && parameters->extradata && parameters->extradata_size > 0) {
                video.codecExtradata.assign(parameters->extradata,
                    parameters->extradata + parameters->extradata_size);
                codecConfigDelivered_ = true;
            }
            if (pendingVideoPackets_.size() >= 64) pendingVideoPackets_.pop_front();
            pendingVideoPackets_.push_back(std::move(video));
        }
        av_packet_unref(packet_);
    }
#else
    (void)outPacket;
    outError = "FFmpeg support is not enabled in this build.";
    return false;
#endif
}

void MpegTsDemuxer::Close() {
#if defined(PLAYLINK_HAS_FFMPEG)
    if (packet_) {
        av_packet_free(&packet_);
    }
    if (formatContext_) {
        avformat_close_input(&formatContext_);
    }
    if (ioContext_) {
        // libavformat may replace the original AVIO buffer while probing or
        // reading. Free the current buffer explicitly before releasing the
        // custom AVIO context, as required by FFmpeg's custom-I/O example.
        av_freep(&ioContext_->buffer);
        avio_context_free(&ioContext_);
    }
#endif
    reader_ = {};
    cancelCallback_ = {};
    callbackError_.clear();
    videoStreamIndex_ = -1;
    audioStreamIndex_ = -1;
    pendingVideoPackets_.clear();
    pendingAudioPackets_.clear();
    codecConfigDelivered_ = false;
    audioCodecConfigDelivered_ = false;
    opened_ = false;
}

#if defined(PLAYLINK_HAS_FFMPEG)
int MpegTsDemuxer::ReadCallback(void* opaque, uint8_t* buffer, int bufferSize) {
    if (!opaque) {
        return AVERROR(EINVAL);
    }
    return static_cast<MpegTsDemuxer*>(opaque)->ReadTransport(buffer, bufferSize);
}

int MpegTsDemuxer::ReadTransport(uint8_t* buffer, int bufferSize) {
    if (!reader_ || !buffer || bufferSize <= 0) {
        return AVERROR(EINVAL);
    }
    // SRT polling is deliberately non-blocking. FFmpeg's probing stage,
    // however, needs a little time to receive PAT/PMT and the first video
    // packets. Wait here (on the ingest worker, never the UI thread) for a
    // cancellable wait instead of making avformat_open_input fail immediately.
    constexpr auto retryDelay = std::chrono::milliseconds(10);
    for (;;) {
        if (cancelCallback_ && cancelCallback_()) {
            callbackError_ = "SRT reception was stopped.";
            return AVERROR_EXIT;
        }
        const int bytesRead = reader_(buffer, bufferSize, callbackError_);
        if (bytesRead > 0) {
            callbackError_.clear();
            return bytesRead;
        }
        if (bytesRead < 0) {
            if (callbackError_.empty()) {
                callbackError_ = "SRT transport reader failed.";
            }
            return AVERROR(EIO);
        }
        std::this_thread::sleep_for(retryDelay);
    }
}
#endif

} // namespace playlink::ingest
