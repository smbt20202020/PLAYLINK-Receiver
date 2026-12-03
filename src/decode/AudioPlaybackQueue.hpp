#pragma once

#include "decode/AudioDecoder.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <mutex>
#include <vector>

namespace playlink::decode {

// Thread-safe bounded PCM queue for a real-time audio render consumer.
// Input blocks are planar float PCM at 48 kHz stereo; reads are interleaved.
class AudioPlaybackQueue {
public:
    struct Limits {
        std::size_t maxQueuedSamples = 96000; // two seconds at 48 kHz
        std::size_t maxQueuedBytes = 768000;  // 48 kHz, stereo, float
    };

    struct Stats {
        std::size_t queuedSamples = 0;
        std::size_t queuedBytes = 0;
        std::size_t blocks = 0;
        uint64_t samplesWritten = 0;
        uint64_t samplesRead = 0;
        uint64_t rejectedBlocks = 0;
    };

    AudioPlaybackQueue() = default;
    explicit AudioPlaybackQueue(Limits limits) : limits_(limits) {}

    bool Push(const DecodedAudioFrame& frame) {
        if (frame.sampleRate != 48000 || frame.channels != 2 ||
            frame.sampleCount <= 0 ||
            frame.ptsSamples == (std::numeric_limits<int64_t>::min)()) {
            std::lock_guard<std::mutex> lock(mutex_);
            ++stats_.rejectedBlocks;
            return false;
        }
        const std::size_t sampleCount = static_cast<std::size_t>(frame.sampleCount);
        if (frame.ptsSamples > (std::numeric_limits<int64_t>::max)() -
                                   static_cast<int64_t>(sampleCount) ||
            sampleCount > (std::numeric_limits<std::size_t>::max)() / 2U ||
            frame.samples.size() != sampleCount * 2U ||
            sampleCount > (std::numeric_limits<std::size_t>::max)() / (2U * sizeof(float))) {
            std::lock_guard<std::mutex> lock(mutex_);
            ++stats_.rejectedBlocks;
            return false;
        }
        const std::size_t bytes = sampleCount * 2U * sizeof(float);
        std::lock_guard<std::mutex> lock(mutex_);
        if (limits_.maxQueuedSamples == 0 || limits_.maxQueuedBytes == 0 ||
            sampleCount > limits_.maxQueuedSamples -
                (std::min)(stats_.queuedSamples, limits_.maxQueuedSamples) ||
            bytes > limits_.maxQueuedBytes -
                (std::min)(stats_.queuedBytes, limits_.maxQueuedBytes)) {
            ++stats_.rejectedBlocks;
            return false;
        }
        Block block;
        block.samples = frame.samples;
        block.sampleCount = sampleCount;
        block.ptsSamples = frame.ptsSamples;
        blocks_.push_back(std::move(block));
        stats_.queuedSamples += sampleCount;
        stats_.queuedBytes += bytes;
        ++stats_.blocks;
        stats_.samplesWritten += sampleCount;
        return true;
    }

    bool PeekNextPtsSamples(int64_t& ptsSamples) const {
        ptsSamples = (std::numeric_limits<int64_t>::min)();
        std::lock_guard<std::mutex> lock(mutex_);
        if (blocks_.empty()) return false;
        ptsSamples = blocks_.front().ptsSamples +
                     static_cast<int64_t>(blocks_.front().offset);
        return true;
    }

    // Copies at most maxFrames stereo frames into interleaved output.
    // firstPtsSamples is the timestamp of the first returned frame.
    std::size_t Read(float* output, std::size_t maxFrames, int64_t& firstPtsSamples) {
        firstPtsSamples = (std::numeric_limits<int64_t>::min)();
        if (!output || maxFrames == 0) return 0;
        std::lock_guard<std::mutex> lock(mutex_);
        std::size_t written = 0;
        while (written < maxFrames && !blocks_.empty()) {
            Block& block = blocks_.front();
            const std::size_t available = block.sampleCount - block.offset;
            const std::size_t count = (std::min)(available, maxFrames - written);
            if (written == 0) {
                firstPtsSamples = block.ptsSamples + static_cast<int64_t>(block.offset);
            }
            for (std::size_t i = 0; i < count; ++i) {
                output[(written + i) * 2U] =
                    block.samples[block.offset + i];
                output[(written + i) * 2U + 1U] =
                    block.samples[block.sampleCount + block.offset + i];
            }
            block.offset += count;
            written += count;
            stats_.queuedSamples -= count;
            stats_.queuedBytes -= count * 2U * sizeof(float);
            stats_.samplesRead += count;
            if (block.offset == block.sampleCount) {
                blocks_.pop_front();
                --stats_.blocks;
            }
        }
        return written;
    }

    Stats GetStats() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return stats_;
    }

    void Clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        blocks_.clear();
        stats_.queuedSamples = 0;
        stats_.queuedBytes = 0;
        stats_.blocks = 0;
    }

private:
    struct Block {
        std::vector<float> samples;
        std::size_t sampleCount = 0;
        std::size_t offset = 0;
        int64_t ptsSamples = 0;
    };

    Limits limits_{};
    mutable std::mutex mutex_;
    std::deque<Block> blocks_;
    Stats stats_{};
};

} // namespace playlink::decode
