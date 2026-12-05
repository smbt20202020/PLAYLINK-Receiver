#include "decode/AudioClockPresentation.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (false)

int main() {
    using playlink::decode::AudioClockRateEstimator;
    using playlink::decode::AudioClockSnapshot;
    using playlink::decode::TryMapAudioClockDeadline;

    AudioClockRateEstimator estimator;
    CHECK(!estimator.Observe(0, 1000000, 48000));
    CHECK(!estimator.HasMeasuredFrequency());
    CHECK(estimator.Observe(24024, 6000000, 48000));
    CHECK(estimator.HasMeasuredFrequency());
    CHECK(std::abs(estimator.GetEffectiveFrequency(48000) - 48048.0) < 0.1);
    CHECK(estimator.Observe(48048, 11000000, 48000));
    CHECK(std::abs(estimator.GetEffectiveFrequency(48000) - 48048.0) < 0.1);

    // An implausible discontinuity invalidates the estimate and falls back
    // to the frequency reported by WASAPI.
    CHECK(!estimator.Observe(200000, 16000000, 48000));
    CHECK(!estimator.HasMeasuredFrequency());
    CHECK(estimator.GetEffectiveFrequency(48000) == 48000.0);

    AudioClockSnapshot snapshot;
    snapshot.devicePosition = 0;
    snapshot.qpcPosition100ns = 10000000;
    snapshot.deviceFrequency = 48000;
    snapshot.effectiveFrequency = 48000.0;
    snapshot.qpcFrequency = 10000000;
    snapshot.mediaAnchorSamples = 0;

    int64_t deadline = 0;
    CHECK(TryMapAudioClockDeadline(snapshot, 0, 10000000, 5000000000LL, deadline));
    CHECK(deadline == 5000000000LL);
    CHECK(TryMapAudioClockDeadline(snapshot, 48000, 10000000, 5000000000LL, deadline));
    CHECK(deadline == 6000000000LL);
    CHECK(TryMapAudioClockDeadline(snapshot, -24000, 10000000, 5000000000LL, deadline));
    CHECK(deadline == 4500000000LL);

    // A measured device rate faster than nominal makes the video deadline
    // follow the actual audio clock instead of the nominal 48 kHz timeline.
    snapshot.effectiveFrequency = 48048.0;
    CHECK(TryMapAudioClockDeadline(snapshot, 48000, 10000000, 5000000000LL, deadline));
    CHECK(std::llabs(deadline - 5999000999LL) <= 2);

    // A current device position halfway through the stream maps the remaining
    // media duration, not the entire duration from stream start.
    snapshot.devicePosition = 24000;
    snapshot.qpcPosition100ns = 15000000;
    snapshot.effectiveFrequency = 48000.0;
    CHECK(TryMapAudioClockDeadline(snapshot, 48000, 15000000, 5000000000LL, deadline));
    CHECK(deadline == 5500000000LL);

    // WASAPI device positions may be nonzero at stream start. The media
    // anchor must map to the captured device-clock anchor, not device tick 0.
    snapshot.deviceAnchorPosition = 240000;
    snapshot.devicePosition = 264000;
    snapshot.qpcPosition100ns = 15000000;
    snapshot.mediaAnchorSamples = 0;
    CHECK(TryMapAudioClockDeadline(snapshot, 48000, 15000000, 5000000000LL, deadline));
    CHECK(deadline == 5500000000LL);

    // Signed media anchors are valid.
    snapshot.deviceAnchorPosition = 0;
    snapshot.devicePosition = 0;
    snapshot.qpcPosition100ns = 10000000;
    snapshot.mediaAnchorSamples = -48000;
    CHECK(TryMapAudioClockDeadline(snapshot, 0, 10000000, 5000000000LL, deadline));
    CHECK(deadline == 6000000000LL);

    CHECK(!TryMapAudioClockDeadline(snapshot,
        (std::numeric_limits<int64_t>::min)(), 10000000, 5000000000LL, deadline));
    snapshot.qpcFrequency = 0;
    CHECK(!TryMapAudioClockDeadline(snapshot, 0, 10000000, 5000000000LL, deadline));
    snapshot.qpcFrequency = 10000000;
    snapshot.qpcPosition100ns = 0;
    CHECK(!TryMapAudioClockDeadline(snapshot, 0, 10000000, 5000000000LL, deadline));
    snapshot.qpcPosition100ns = 10000000;
    snapshot.mediaAnchorSamples = 0;
    CHECK(!TryMapAudioClockDeadline(snapshot, 48000, 10000000,
        (std::numeric_limits<int64_t>::max)() - 10, deadline));
    return 0;
}
