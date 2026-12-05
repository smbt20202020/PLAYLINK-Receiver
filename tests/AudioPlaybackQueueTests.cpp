#include "decode/AudioPlaybackQueue.hpp"
#include "decode/AudioPresentationOffset.hpp"

#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <cstdint>
#include <limits>

using playlink::decode::AudioPlaybackQueue;
using playlink::decode::DecodedAudioFrame;

static DecodedAudioFrame MakeFrame(int count, int64_t pts, float base) {
    DecodedAudioFrame frame;
    frame.sampleRate = 48000;
    frame.channels = 2;
    frame.sampleCount = count;
    frame.ptsSamples = pts;
    frame.samples.resize(static_cast<std::size_t>(count) * 2U);
    for (int i = 0; i < count; ++i) {
        frame.samples[static_cast<std::size_t>(i)] = base + static_cast<float>(i);
        frame.samples[static_cast<std::size_t>(count + i)] = -base - static_cast<float>(i);
    }
    return frame;
}

int main() {
    uint64_t silenceFrames = 999;
    assert(playlink::decode::TryGetAudioSilenceFrames(1000, 1000, silenceFrames));
    assert(silenceFrames == 0);
    assert(playlink::decode::TryGetAudioSilenceFrames(1000, 1048, silenceFrames));
    assert(silenceFrames == 48);
    assert(playlink::decode::TryGetAudioSilenceFrames(-100, 100, silenceFrames));
    assert(silenceFrames == 200);
    assert(!playlink::decode::TryGetAudioSilenceFrames(100, 99, silenceFrames));
    assert(silenceFrames == 0);
    assert(!playlink::decode::TryGetAudioSilenceFrames(
        -100, (std::numeric_limits<int64_t>::max)(), silenceFrames));
    assert(silenceFrames == 0);

    uint64_t remainingSilence = 150;
    assert(playlink::decode::ConsumeLeadingAudioSilenceFrames(remainingSilence, 64) == 64);
    assert(remainingSilence == 86);
    assert(playlink::decode::ConsumeLeadingAudioSilenceFrames(remainingSilence, 100) == 86);
    assert(remainingSilence == 0);
    assert(playlink::decode::ConsumeLeadingAudioSilenceFrames(remainingSilence, 32) == 0);
    assert(remainingSilence == 0);

    AudioPlaybackQueue queue({8, 8U * 2U * sizeof(float)});
    auto first = MakeFrame(5, 1000, 1.0F);
    auto second = MakeFrame(3, 1005, 10.0F);
    assert(queue.Push(first));
    assert(queue.Push(second));
    int64_t nextPts = 0;
    assert(queue.PeekNextPtsSamples(nextPts) && nextPts == 1000);
    assert(!queue.Push(MakeFrame(1, 1008, 20.0F)));
    auto stats = queue.GetStats();
    assert(stats.queuedSamples == 8);
    assert(stats.queuedBytes == 8U * 2U * sizeof(float));
    assert(stats.blocks == 2);
    assert(stats.rejectedBlocks == 1);

    std::array<float, 6> output{};
    int64_t pts = 0;
    assert(queue.Read(output.data(), 3, pts) == 3);
    assert(pts == 1000);
    assert(queue.PeekNextPtsSamples(nextPts) && nextPts == 1003);
    assert(output[0] == 1.0F && output[1] == -1.0F);
    assert(output[4] == 3.0F && output[5] == -3.0F);
    stats = queue.GetStats();
    assert(stats.queuedSamples == 5);
    assert(stats.queuedBytes == 5U * 2U * sizeof(float));
    assert(stats.blocks == 2);

    std::array<float, 12> remainder{};
    assert(queue.Read(remainder.data(), 6, pts) == 5);
    assert(pts == 1003);
    assert(remainder[0] == 4.0F && remainder[1] == -4.0F);
    assert(remainder[4] == 10.0F && remainder[5] == -10.0F);
    stats = queue.GetStats();
    assert(stats.queuedSamples == 0 && stats.queuedBytes == 0 && stats.blocks == 0);
    assert(stats.samplesWritten == 8 && stats.samplesRead == 8);
    assert(queue.Read(remainder.data(), 6, pts) == 0);
    assert(!queue.PeekNextPtsSamples(nextPts));
    assert(pts == (std::numeric_limits<int64_t>::min)());

    auto invalid = MakeFrame(2, 2000, 1.0F);
    invalid.sampleRate = 44100;
    assert(!queue.Push(invalid));
    invalid = MakeFrame(2, 2000, 1.0F);
    invalid.samples.pop_back();
    assert(!queue.Push(invalid));
    invalid = MakeFrame(2, (std::numeric_limits<int64_t>::min)(), 1.0F);
    assert(!queue.Push(invalid));

    invalid = MakeFrame(2, (std::numeric_limits<int64_t>::max)() - 1, 1.0F);
    assert(!queue.Push(invalid));

    assert(queue.Push(MakeFrame(2, 3000, 2.0F)));
    queue.Clear();
    assert(!queue.PeekNextPtsSamples(nextPts));
    stats = queue.GetStats();
    assert(stats.queuedSamples == 0 && stats.queuedBytes == 0 && stats.blocks == 0);
    assert(stats.samplesWritten == 10 && stats.samplesRead == 8);

    // Timestamp-aligned reads preserve gaps as silence and never join
    // audio blocks across a discontinuity without accounting for their PTS.
    AudioPlaybackQueue gapQueue;
    assert(gapQueue.Push(MakeFrame(3, 100, 1.0F)));
    assert(gapQueue.Push(MakeFrame(2, 105, 10.0F)));
    std::array<float, 16> aligned{};
    assert(gapQueue.ReadAligned(aligned.data(), 8, 100) == 5);
    assert(aligned[0] == 1.0F && aligned[2] == 2.0F && aligned[4] == 3.0F);
    assert(aligned[6] == 0.0F && aligned[7] == 0.0F);
    assert(aligned[10] == 10.0F && aligned[12] == 11.0F);
    assert(aligned[14] == 0.0F && aligned[15] == 0.0F);

    // Partial render reads carry the expected cursor across calls: the
    // second half of a gap is silence, followed by the correctly timed block.
    AudioPlaybackQueue partialGapQueue;
    assert(partialGapQueue.Push(MakeFrame(3, 300, 15.0F)));
    assert(partialGapQueue.Push(MakeFrame(2, 305, 25.0F)));
    assert(partialGapQueue.ReadAligned(aligned.data(), 4, 300) == 3);
    assert(aligned[0] == 15.0F && aligned[4] == 17.0F);
    assert(aligned[6] == 0.0F && aligned[7] == 0.0F);
    assert(partialGapQueue.ReadAligned(aligned.data(), 4, 304) == 2);
    assert(aligned[0] == 0.0F && aligned[1] == 0.0F);
    assert(aligned[2] == 25.0F && aligned[4] == 26.0F);
    assert(aligned[6] == 0.0F && aligned[7] == 0.0F);

    // Overlapping blocks are trimmed so a media sample is not played twice.
    AudioPlaybackQueue overlapQueue;
    assert(overlapQueue.Push(MakeFrame(4, 200, 20.0F)));
    assert(overlapQueue.Push(MakeFrame(4, 202, 30.0F)));
    assert(overlapQueue.ReadAligned(aligned.data(), 6, 200) == 6);
    assert(aligned[0] == 20.0F && aligned[6] == 23.0F);
    assert(aligned[8] == 32.0F && aligned[10] == 33.0F);
    assert(overlapQueue.GetStats().samplesDiscarded == 2);

    // A late block after an underrun is trimmed against the render cursor.
    AudioPlaybackQueue lateQueue;
    assert(lateQueue.Push(MakeFrame(4, 497, 40.0F)));
    assert(lateQueue.ReadAligned(aligned.data(), 4, 500) == 1);
    assert(aligned[0] == 43.0F);
    assert(aligned[2] == 0.0F && aligned[6] == 0.0F);
    assert(lateQueue.Push(MakeFrame(3, 503, 50.0F)));
    assert(lateQueue.ReadAligned(aligned.data(), 3, 504) == 2);
    assert(aligned[0] == 51.0F && aligned[2] == 52.0F);
    assert(aligned[4] == 0.0F);
    assert(lateQueue.GetStats().samplesDiscarded == 4);

    // A rejected block does not poison subsequent queue recovery.
    AudioPlaybackQueue recoveryQueue({2, 2U * 2U * sizeof(float)});
    assert(recoveryQueue.Push(MakeFrame(2, 700, 60.0F)));
    assert(!recoveryQueue.Push(MakeFrame(1, 702, 70.0F)));
    assert(recoveryQueue.ReadAligned(aligned.data(), 2, 700) == 2);
    assert(recoveryQueue.Push(MakeFrame(2, 702, 80.0F)));
    assert(recoveryQueue.ReadAligned(aligned.data(), 2, 702) == 2);
    assert(aligned[0] == 80.0F && aligned[2] == 81.0F);
    assert(recoveryQueue.GetStats().rejectedBlocks == 1);

    // PTS gaps spanning almost the full signed range must not overflow
    // the unsigned gap arithmetic or consume a future block prematurely.
    AudioPlaybackQueue extremeGapQueue;
    const int64_t minPts = (std::numeric_limits<int64_t>::min)();
    const int64_t maxPts = (std::numeric_limits<int64_t>::max)();
    assert(extremeGapQueue.Push(MakeFrame(2, maxPts - 2, 90.0F)));
    std::array<float, 8> extremeOutput{};
    assert(extremeGapQueue.ReadAligned(
        extremeOutput.data(), 4, minPts + 1) == 0);
    for (float sample : extremeOutput) assert(sample == 0.0F);
    assert(extremeGapQueue.GetStats().queuedSamples == 2);
    assert(extremeGapQueue.ReadAligned(
        extremeOutput.data(), 4, maxPts - 4) == 2);
    assert(extremeOutput[0] == 0.0F && extremeOutput[2] == 0.0F);
    assert(extremeOutput[4] == 90.0F && extremeOutput[6] == 91.0F);
    assert(extremeGapQueue.GetStats().queuedSamples == 0);

    // Negative timestamps close to INT64_MIN remain readable, and a final
    // block ending exactly at INT64_MAX is trimmed without signed overflow.
    AudioPlaybackQueue negativeBoundaryQueue;
    assert(negativeBoundaryQueue.Push(MakeFrame(2, minPts + 1, 100.0F)));
    assert(negativeBoundaryQueue.ReadAligned(
        extremeOutput.data(), 2, minPts + 1) == 2);
    assert(extremeOutput[0] == 100.0F && extremeOutput[1] == -100.0F);
    assert(extremeOutput[2] == 101.0F && extremeOutput[3] == -101.0F);

    AudioPlaybackQueue positiveBoundaryQueue;
    assert(positiveBoundaryQueue.Push(MakeFrame(3, maxPts - 3, 110.0F)));
    assert(positiveBoundaryQueue.ReadAligned(
        extremeOutput.data(), 3, maxPts - 2) == 2);
    assert(extremeOutput[0] == 111.0F && extremeOutput[1] == -111.0F);
    assert(extremeOutput[2] == 112.0F && extremeOutput[3] == -112.0F);
    assert(positiveBoundaryQueue.GetStats().samplesDiscarded == 1);

    AudioPlaybackQueue zeroCapacity({0, 0});
    assert(!zeroCapacity.Push(MakeFrame(1, 0, 1.0F)));
    return 0;
}
