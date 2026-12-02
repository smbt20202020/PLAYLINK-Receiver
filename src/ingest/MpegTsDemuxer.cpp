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
        if (formatContext_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            videoStreamIndex_ = static_cast<int>(i);
            break;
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

bool MpegTsDemuxer::ReadNextVideoPacket(DemuxedVideoPacket& outPacket, std::string& outError) {
    outError.clear();
    outPacket = {};
#if defined(PLAYLINK_HAS_FFMPEG)
    if (!opened_ || !formatContext_ || !packet_) {
        outError = "MPEG-TS demuxer is not open.";
        return false;
    }

    for (;;) {
        const int result = av_read_frame(formatContext_, packet_);
        if (result < 0) {
            if (!callbackError_.empty()) {
                outError = callbackError_;
            } else if (result == AVERROR(EAGAIN)) {
                outError = "No SRT transport data is available yet.";
            } else if (result == AVERROR_EOF) {
                outError = "The MPEG-TS input has ended.";
            } else {
                char errorBuffer[AV_ERROR_MAX_STRING_SIZE]{};
                av_strerror(result, errorBuffer, sizeof(errorBuffer));
                outError = std::string("MPEG-TS demux error: ") + errorBuffer;
            }
            return false;
        }

        if (packet_->stream_index == videoStreamIndex_) {
            const AVStream* stream = formatContext_->streams[videoStreamIndex_];
            const AVCodecParameters* parameters = stream->codecpar;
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
    codecConfigDelivered_ = false;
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
