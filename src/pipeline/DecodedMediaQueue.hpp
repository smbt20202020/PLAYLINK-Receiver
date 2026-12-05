#pragma once
#include "decode/AudioDecoder.hpp"
#include "decode/FrameDecoder.hpp"
#include <cstddef>
#include <deque>
#include <limits>
#include <utility>
#include <variant>

namespace playlink::pipeline {

// Bounded FIFO in demux/decode order. Do not sort by PTS here: B-frame
// decode order differs from presentation order. The scheduler handles PTS.
class DecodedMediaQueue {
public:
    static constexpr std::size_t kDefaultMaximumItems = 256;
    static constexpr std::size_t kDefaultMaximumBytes = 256U * 1024U * 1024U;

    explicit DecodedMediaQueue(
        std::size_t maximumItems = kDefaultMaximumItems,
        std::size_t maximumBytes = kDefaultMaximumBytes) noexcept
        : maximumItems_(maximumItems), maximumBytes_(maximumBytes) {}

    bool PushVideo(decode::DecodedFrame frame) {
        if (frame.pixels.empty()) return true;
        const std::size_t bytes = frame.pixels.size();
        return TryPush(std::move(frame), bytes);
    }

    bool PushAudio(decode::DecodedAudioFrame frame) {
        if (frame.sampleCount <= 0 || frame.samples.empty()) return true;
        if (frame.samples.size() > (std::numeric_limits<std::size_t>::max)() / sizeof(float))
            return false;
        const std::size_t bytes = frame.samples.size() * sizeof(float);
        return TryPush(std::move(frame), bytes);
    }

    bool TryPop(decode::DecodedFrame& video, decode::DecodedAudioFrame& audio,
                bool& isAudio) {
        video = {};
        audio = {};
        isAudio = false;
        if (queue_.empty()) return false;
        if (auto* frame = std::get_if<decode::DecodedFrame>(&queue_.front())) {
            queuedBytes_ -= frame->pixels.size();
            video = std::move(*frame);
        } else {
            auto& audioFrame = std::get<decode::DecodedAudioFrame>(queue_.front());
            queuedBytes_ -= audioFrame.samples.size() * sizeof(float);
            audio = std::move(audioFrame);
            isAudio = true;
        }
        queue_.pop_front();
        return true;
    }

    void Clear() noexcept {
        queue_.clear();
        queuedBytes_ = 0;
    }
    bool Empty() const noexcept { return queue_.empty(); }
    std::size_t Size() const noexcept { return queue_.size(); }
    std::size_t QueuedBytes() const noexcept { return queuedBytes_; }

private:
    template <typename Frame>
    bool TryPush(Frame frame, std::size_t bytes) {
        if (maximumItems_ == 0 || maximumBytes_ == 0 ||
            queue_.size() >= maximumItems_ || queuedBytes_ > maximumBytes_ ||
            bytes > maximumBytes_ - queuedBytes_) return false;
        queue_.emplace_back(std::move(frame));
        queuedBytes_ += bytes;
        return true;
    }

    std::deque<std::variant<decode::DecodedFrame, decode::DecodedAudioFrame>> queue_;
    std::size_t maximumItems_;
    std::size_t maximumBytes_;
    std::size_t queuedBytes_ = 0;
};
} // namespace playlink::pipeline
