#pragma once

#include "decode/AudioDecoder.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cmath>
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
        uint64_t samplesDiscarded = 0;
        uint64_t rejectedBlocks = 0;
        float peakSampleMagnitude = 0.0F;
        uint64_t maxLateSamples = 0;
        uint64_t maxOverlapSamples = 0;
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

    // Fills one contiguous section of the render timeline. Gaps and
    // underruns remain silence; samples older than expectedPtsSamples are
    // discarded, and overlapping blocks are trimmed before copying.
    // The return value counts audio frames copied (not silence frames).
    std::size_t ReadAligned(float* output, std::size_t maxFrames,
                            int64_t expectedPtsSamples) {
        if (!output || maxFrames == 0 ||
            maxFrames > (std::numeric_limits<std::size_t>::max)() / 2U ||
            maxFrames > static_cast<std::size_t>((std::numeric_limits<int64_t>::max)())) {
            return 0;
        }
        std::fill(output, output + maxFrames * 2U, 0.0F);
        if (expectedPtsSamples == (std::numeric_limits<int64_t>::min)()) return 0;

        std::lock_guard<std::mutex> lock(mutex_);
        std::size_t written = 0;
        std::size_t copiedAudioFrames = 0;
        int64_t cursor = expectedPtsSamples;
        const uint64_t maxPts = static_cast<uint64_t>((std::numeric_limits<int64_t>::max)());

        while (written < maxFrames && !blocks_.empty()) {
            Block& block = blocks_.front();
            const int64_t blockPts = block.ptsSamples + static_cast<int64_t>(block.offset);
            const int64_t blockEnd = block.ptsSamples + static_cast<int64_t>(block.sampleCount);
            const std::size_t available = block.sampleCount - block.offset;

            if (blockEnd <= cursor) {
                const uint64_t lateSamples = static_cast<uint64_t>(cursor) -
                                             static_cast<uint64_t>(blockEnd);
                stats_.maxLateSamples = (std::max)(stats_.maxLateSamples, lateSamples);
                stats_.queuedSamples -= available;
                stats_.queuedBytes -= available * 2U * sizeof(float);
                stats_.samplesDiscarded += available;
                blocks_.pop_front();
                --stats_.blocks;
                continue;
            }

            if (blockPts > cursor) {
                const uint64_t gap = static_cast<uint64_t>(blockPts) -
                                     static_cast<uint64_t>(cursor);
                const std::size_t silenceFrames = static_cast<std::size_t>(
                    (std::min)(gap, static_cast<uint64_t>(maxFrames - written)));
                const uint64_t cursorRoom = maxPts - static_cast<uint64_t>(cursor);
                if (static_cast<uint64_t>(silenceFrames) > cursorRoom) break;
                written += silenceFrames;
                cursor += static_cast<int64_t>(silenceFrames);
                if (written == maxFrames) break;
                continue;
            }

            if (blockPts < cursor) {
                const uint64_t overlap = static_cast<uint64_t>(cursor) -
                                         static_cast<uint64_t>(blockPts);
                stats_.maxOverlapSamples = (std::max)(stats_.maxOverlapSamples, overlap);
                const std::size_t trim = static_cast<std::size_t>(
                    (std::min)(overlap, static_cast<uint64_t>(available)));
                block.offset += trim;
                stats_.queuedSamples -= trim;
                stats_.queuedBytes -= trim * 2U * sizeof(float);
                stats_.samplesDiscarded += trim;
                if (block.offset == block.sampleCount) {
                    blocks_.pop_front();
                    --stats_.blocks;
                }
                continue;
            }

            const std::size_t count = (std::min)(available, maxFrames - written);
            const uint64_t cursorRoom = maxPts - static_cast<uint64_t>(cursor);
            if (static_cast<uint64_t>(count) > cursorRoom) break;
            for (std::size_t i = 0; i < count; ++i) {
                const float left = block.samples[block.offset + i];
                const float right = block.samples[block.sampleCount + block.offset + i];
                output[(written + i) * 2U] = left;
                output[(written + i) * 2U + 1U] = right;
                stats_.peakSampleMagnitude = (std::max)(
                    stats_.peakSampleMagnitude,
                    (std::max)(std::abs(left), std::abs(right)));
            }
            block.offset += count;
            written += count;
            copiedAudioFrames += count;
            cursor += static_cast<int64_t>(count);
            stats_.queuedSamples -= count;
            stats_.queuedBytes -= count * 2U * sizeof(float);
            stats_.samplesRead += count;
            if (block.offset == block.sampleCount) {
                blocks_.pop_front();
                --stats_.blocks;
            }
        }
        return copiedAudioFrames;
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
