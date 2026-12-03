#include "ingest/MpegTsDemuxer.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <cstdlib>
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
#include <libavutil/mathematics.h>
#include <libavutil/log.h>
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

bool CheckedAddTimestamp(int64_t left, int64_t right, int64_t& result) {
    if ((right > 0 && left > (std::numeric_limits<int64_t>::max)() - right) ||
        (right < 0 && left < (std::numeric_limits<int64_t>::min)() - right)) {
        return false;
    }
    result = left + right;
    return true;
}

bool CheckedSubtractTimestamp(int64_t left, int64_t right, int64_t& result) {
    if ((right > 0 && left < (std::numeric_limits<int64_t>::min)() + right) ||
        (right < 0 && left > (std::numeric_limits<int64_t>::max)() + right)) {
        return false;
    }
    result = left - right;
    return true;
}

bool IsValidRescaledTimestamp(int64_t value) {
    return value != (std::numeric_limits<int64_t>::min)() &&
           value != (std::numeric_limits<int64_t>::max)();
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


#if defined(PLAYLINK_HAS_FFMPEG)
bool MpegTsDemuxer::CorrectPacketTimestamps(AVPacket* packet) {
    if (!packet || !formatContext_ || packet->stream_index < 0 ||
        static_cast<unsigned int>(packet->stream_index) >= formatContext_->nb_streams) {
        return true;
    }

    AVStream* stream = formatContext_->streams[packet->stream_index];
    const AVRational timeBase = stream->time_base;
    if (timeBase.num <= 0 || timeBase.den <= 0) return true;

    if (!formatContext_->iformat ||
        (formatContext_->iformat->flags & AVFMT_TS_DISCONT) == 0) {
        return true;
    }

    const AVCodecParameters* parameters = stream->codecpar;
    if (!parameters ||
        (parameters->codec_type != AVMEDIA_TYPE_AUDIO &&
         parameters->codec_type != AVMEDIA_TYPE_VIDEO)) {
        return true;
    }

    auto& state = timestampTrackStates_[packet->stream_index];
    // Temporary CI diagnostics: capture packet timestamps around the injected
    // discontinuity so we can distinguish missing DTS from a PTS/DTS offset jump.
    if (parameters->codec_type == AVMEDIA_TYPE_VIDEO &&
        state.diagnosticPacketCount < 100) {
        const int64_t diagnosticPtsUs = packet->pts == AV_NOPTS_VALUE
            ? AV_NOPTS_VALUE : av_rescale_q(packet->pts, timeBase, AV_TIME_BASE_Q);
        const int64_t diagnosticDtsUs = packet->dts == AV_NOPTS_VALUE
            ? AV_NOPTS_VALUE : av_rescale_q(packet->dts, timeBase, AV_TIME_BASE_Q);
        av_log(formatContext_, AV_LOG_WARNING,
               "PLAYLINK video packet diagnostic #%u: pts=%lld us dts=%lld us duration=%lld\\n",
               state.diagnosticPacketCount,
               static_cast<long long>(diagnosticPtsUs),
               static_cast<long long>(diagnosticDtsUs),
               static_cast<long long>(packet->duration));
        ++state.diagnosticPacketCount;
    }
    // Discontinuities are tracked per elementary stream. MPEG-TS may repair
    // PCR-derived timestamps for one stream while another stream's PES clock
    // remains discontinuous; a single global offset would then shift healthy
    // packets and create alternating false discontinuities.
    int64_t adjusted = 0;
    if (state.discontinuityOffsetUs != 0) {
        const int64_t offsetTicks = av_rescale_q(
            state.discontinuityOffsetUs, AV_TIME_BASE_Q, timeBase);
        if (!IsValidRescaledTimestamp(offsetTicks)) {
            callbackError_ = "Per-stream timestamp discontinuity offset could not be represented in the stream time base.";
            return false;
        }
        if (packet->dts != AV_NOPTS_VALUE) {
            if (!CheckedAddTimestamp(packet->dts, offsetTicks, adjusted)) {
                callbackError_ = "Per-stream corrected packet DTS overflowed.";
                return false;
            }
            packet->dts = adjusted;
        }
        if (packet->pts != AV_NOPTS_VALUE) {
            if (!CheckedAddTimestamp(packet->pts, offsetTicks, adjusted)) {
                callbackError_ = "Per-stream corrected packet PTS overflowed.";
                return false;
            }
            packet->pts = adjusted;
        }
    }
    // PCR handling inside libavformat can smooth DTS while a PES PTS jump
    // remains visible. Keep a separate PTS-only correction based on the
    // composition offset (PTS-DTS), so B-frame reordering remains intact.
    if (packet->pts != AV_NOPTS_VALUE && state.ptsDiscontinuityOffsetUs != 0) {
        const int64_t ptsOffsetTicks = av_rescale_q(
            state.ptsDiscontinuityOffsetUs, AV_TIME_BASE_Q, timeBase);
        if (!IsValidRescaledTimestamp(ptsOffsetTicks) ||
            !CheckedAddTimestamp(packet->pts, ptsOffsetTicks, adjusted)) {
            callbackError_ = "Per-stream PTS discontinuity offset could not be represented.";
            return false;
        }
        packet->pts = adjusted;
    }
    const bool firstPacketForTrack = !state.initialized;
    if (firstPacketForTrack) {
        int64_t initialDtsUs = 0;
        if (packet->pts != AV_NOPTS_VALUE) {
            initialDtsUs = av_rescale_q(packet->pts, timeBase, AV_TIME_BASE_Q);
            if (!IsValidRescaledTimestamp(initialDtsUs)) {
                callbackError_ = "Initial packet PTS could not be represented on the shared media clock.";
                return false;
            }
        }
        state.nextDtsUs = initialDtsUs;
        state.dtsUs = initialDtsUs;
        state.initialized = true;
    }

    if (packet->dts != AV_NOPTS_VALUE) {
        int64_t packetDtsUs = av_rescale_q_rnd(
            packet->dts, timeBase, AV_TIME_BASE_Q,
            static_cast<AVRounding>(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
        if (!IsValidRescaledTimestamp(packetDtsUs)) {
            callbackError_ = "Packet DTS could not be represented on the shared media clock.";
            return false;
        }

        int64_t delta = 0;
        bool discontinuityDetected = false;
        if (!firstPacketForTrack) {
            if (!CheckedSubtractTimestamp(packetDtsUs, state.nextDtsUs, delta)) {
                callbackError_ = "Packet DTS delta overflowed while checking for a discontinuity.";
                return false;
            }
            const bool largeJump =
                delta > 10LL * AV_TIME_BASE || delta < -10LL * AV_TIME_BASE;
            const bool unexpectedBackwardJump =
                state.dtsUs > (std::numeric_limits<int64_t>::min)() + AV_TIME_BASE / 10 &&
                packetDtsUs < state.dtsUs - AV_TIME_BASE / 10;
            discontinuityDetected = largeJump || unexpectedBackwardJump;
        } else if (hasLastTimestampUs_) {
            if (!CheckedSubtractTimestamp(packetDtsUs, lastTimestampUs_, delta)) {
                callbackError_ = "Inter-stream DTS delta overflowed while checking for a discontinuity.";
                return false;
            }
            discontinuityDetected =
                delta > 10LL * AV_TIME_BASE || delta < -10LL * AV_TIME_BASE;
        }

        if (discontinuityDetected) {
            int64_t newOffset = 0;
            if (!CheckedSubtractTimestamp(state.discontinuityOffsetUs, delta, newOffset)) {
                callbackError_ = "Per-stream accumulated timestamp discontinuity offset overflowed.";
                return false;
            }
            const int64_t correctionTicks = av_rescale_q(delta, AV_TIME_BASE_Q, timeBase);
            if (!IsValidRescaledTimestamp(correctionTicks)) {
                callbackError_ = "Timestamp discontinuity correction could not be represented in the stream time base.";
                return false;
            }
            int64_t corrected = 0;
            if (!CheckedSubtractTimestamp(packet->dts, correctionTicks, corrected)) {
                callbackError_ = "Discontinuity-corrected packet DTS overflowed.";
                return false;
            }
            packet->dts = corrected;
            if (packet->pts != AV_NOPTS_VALUE) {
                if (!CheckedSubtractTimestamp(packet->pts, correctionTicks, corrected)) {
                    callbackError_ = "Discontinuity-corrected packet PTS overflowed.";
                    return false;
                }
                packet->pts = corrected;
            }
            state.discontinuityOffsetUs = newOffset;
            av_log(formatContext_, AV_LOG_WARNING,
                   "PLAYLINK corrected timestamp jump on stream %d (PID %d): delta=%lld us, per-stream offset=%lld us\\n",
                   packet->stream_index, stream->id, static_cast<long long>(delta),
                   static_cast<long long>(newOffset));
            packetDtsUs = state.nextDtsUs;
        }
        state.nextDtsUs = packetDtsUs;
        state.dtsUs = packetDtsUs;
        lastTimestampUs_ = packetDtsUs;
        hasLastTimestampUs_ = true;
    } else {
        state.dtsUs = state.nextDtsUs;
    }

    if (packet->pts != AV_NOPTS_VALUE &&
        (packet->dts != AV_NOPTS_VALUE || state.initialized)) {
        const int64_t ptsUs = av_rescale_q_rnd(
            packet->pts, timeBase, AV_TIME_BASE_Q,
            static_cast<AVRounding>(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
        // libavformat may discard DTS on the first packet after a backward
        // transport discontinuity. In that case use the demux track's already
        // maintained next-DTS estimate solely to detect a PTS/DTS composition
        // jump; never replace the missing packet DTS with this estimate.
        const int64_t dtsUs = packet->dts != AV_NOPTS_VALUE
            ? av_rescale_q_rnd(
                packet->dts, timeBase, AV_TIME_BASE_Q,
                static_cast<AVRounding>(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX))
            : state.dtsUs;
        int64_t compositionOffsetUs = 0;
        if (!IsValidRescaledTimestamp(ptsUs) || !IsValidRescaledTimestamp(dtsUs) ||
            !CheckedSubtractTimestamp(ptsUs, dtsUs, compositionOffsetUs)) {
            callbackError_ = "Packet PTS-DTS composition offset could not be represented.";
            return false;
        }
        if (state.hasPtsDtsOffset) {
            int64_t compositionDeltaUs = 0;
            if (!CheckedSubtractTimestamp(
                    compositionOffsetUs, state.lastPtsDtsOffsetUs, compositionDeltaUs)) {
                callbackError_ = "Packet PTS-DTS discontinuity delta overflowed.";
                return false;
            }
            constexpr int64_t kCompositionDiscontinuityThresholdUs = AV_TIME_BASE / 10;
            if (compositionDeltaUs > kCompositionDiscontinuityThresholdUs ||
                compositionDeltaUs < -kCompositionDiscontinuityThresholdUs) {
                int64_t newPtsOffsetUs = 0;
                if (!CheckedSubtractTimestamp(
                        state.ptsDiscontinuityOffsetUs, compositionDeltaUs, newPtsOffsetUs)) {
                    callbackError_ = "Accumulated PTS discontinuity offset overflowed.";
                    return false;
                }
                const int64_t correctionTicks = av_rescale_q(
                    -compositionDeltaUs, AV_TIME_BASE_Q, timeBase);
                if (!IsValidRescaledTimestamp(correctionTicks) ||
                    !CheckedAddTimestamp(packet->pts, correctionTicks, adjusted)) {
                    callbackError_ = "PTS discontinuity correction could not be represented.";
                    return false;
                }
                packet->pts = adjusted;
                state.ptsDiscontinuityOffsetUs = newPtsOffsetUs;
                compositionOffsetUs = state.lastPtsDtsOffsetUs;
                av_log(formatContext_, AV_LOG_WARNING,
                       "PLAYLINK corrected PTS composition jump on stream %d (PID %d): delta=%lld us, PTS offset=%lld us\\n",
                       packet->stream_index, stream->id,
                       static_cast<long long>(compositionDeltaUs),
                       static_cast<long long>(newPtsOffsetUs));
            }
        }
        // Keep the baseline anchored to genuine DTS-bearing packets. The
        // estimate is a one-packet diagnostic reference, not a new baseline.
        if (packet->dts != AV_NOPTS_VALUE) {
            state.lastPtsDtsOffsetUs = compositionOffsetUs;
            state.hasPtsDtsOffset = true;
        }
    }

    int64_t stepUs = 0;
    if (parameters->codec_type == AVMEDIA_TYPE_AUDIO) {
        if (parameters->sample_rate > 0 && parameters->frame_size > 0) {
            stepUs = (static_cast<int64_t>(AV_TIME_BASE) *
                      parameters->frame_size) / parameters->sample_rate;
        } else if (packet->duration > 0) {
            stepUs = av_rescale_q(packet->duration, timeBase, AV_TIME_BASE_Q);
        }
    } else if (packet->duration > 0) {
        stepUs = av_rescale_q(packet->duration, timeBase, AV_TIME_BASE_Q);
    } else if (parameters->framerate.num > 0 && parameters->framerate.den > 0) {
        stepUs = av_rescale_q(1, av_inv_q(parameters->framerate), AV_TIME_BASE_Q);
    }

    int64_t nextDts = 0;
    if (stepUs > 0) {
        if (!CheckedAddTimestamp(state.nextDtsUs, stepUs, nextDts)) {
            callbackError_ = "Expected next DTS overflowed while advancing the stream clock.";
            return false;
        }
        state.nextDtsUs = nextDts;
    }
    return true;
}
#endif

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
        if (!CorrectPacketTimestamps(packet_)) {
            av_packet_unref(packet_);
            outError = callbackError_;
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
        if (!CorrectPacketTimestamps(packet_)) {
            av_packet_unref(packet_);
            outError = callbackError_;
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
        if (!CorrectPacketTimestamps(packet_)) {
            av_packet_unref(packet_);
            outError = callbackError_;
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
    timestampTrackStates_.clear();
    hasLastTimestampUs_ = false;
    lastTimestampUs_ = 0;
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
