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

    AudioPlaybackQueue zeroCapacity({0, 0});
    assert(!zeroCapacity.Push(MakeFrame(1, 0, 1.0F)));
    return 0;
}
