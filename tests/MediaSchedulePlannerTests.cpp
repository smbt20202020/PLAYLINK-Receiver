#include "decode/MediaSchedulePlanner.hpp"

#include <cassert>
#include <cstdint>
#include <limits>

using playlink::decode::MediaSchedulePlan;
using playlink::decode::MediaSchedulePlanner;
using playlink::decode::ScheduledMediaKind;

int main() {
    constexpr int64_t noPts = MediaSchedulePlanner::kNoTimestamp;

    // Startup waits for both expected tracks; missing PTS never counts.
    MediaSchedulePlanner av(true, true, 250000000);
    MediaSchedulePlan plan;
    assert(!av.Observe(ScheduledMediaKind::Video, noPts));
    assert(!av.TryCreatePlan(1000000000, plan));
    assert(av.Observe(ScheduledMediaKind::Video, 48000));
    assert(!av.TryCreatePlan(1000000000, plan));
    assert(av.Observe(ScheduledMediaKind::Audio, 24000));
    assert(av.TryCreatePlan(1000000000, plan));
    assert(plan.mediaAnchorSamples == 24000);
    assert(plan.monotonicAnchorNs == 1250000000);
    assert(av.IsStarted());

    // The resulting plan is stable and later observations cannot move it.
    MediaSchedulePlan repeated;
    assert(av.TryCreatePlan(9000000000, repeated));
    assert(repeated.mediaAnchorSamples == plan.mediaAnchorSamples);
    assert(repeated.monotonicAnchorNs == plan.monotonicAnchorNs);
    assert(!av.Observe(ScheduledMediaKind::Audio, 30000));

    // Video-only streams can start without waiting for an audio track.
    MediaSchedulePlanner videoOnly(true, false, 0);
    assert(videoOnly.Observe(ScheduledMediaKind::Video, 0));
    assert(videoOnly.TryCreatePlan(700, plan));
    assert(plan.mediaAnchorSamples == 0);
    assert(plan.monotonicAnchorNs == 700);

    // Negative timestamps are valid, and audio-only planning is supported
    // for deterministic policy tests even though the current receiver needs video.
    MediaSchedulePlanner audioOnly(false, true, 10);
    assert(audioOnly.Observe(ScheduledMediaKind::Audio, -48000));
    assert(audioOnly.TryCreatePlan(100, plan));
    assert(plan.mediaAnchorSamples == -48000);
    assert(plan.monotonicAnchorNs == 110);

    // Invalid configurations and overflow are rejected without starting.
    MediaSchedulePlanner neither(false, false, 0);
    assert(!neither.IsValid());
    assert(!neither.TryCreatePlan(0, plan));

    MediaSchedulePlanner invalidLead(true, false, -1);
    assert(!invalidLead.IsValid());

    MediaSchedulePlanner overflow(true, false, 1);
    assert(overflow.Observe(ScheduledMediaKind::Video, 1));
    assert(!overflow.TryCreatePlan((std::numeric_limits<int64_t>::max)(), plan));
    assert(!overflow.IsStarted());

    // Reconnect resets first-track observations and requires fresh timestamps.
    av.Reset();
    assert(!av.IsStarted());
    assert(!av.TryCreatePlan(2000000000, plan));
    assert(av.Observe(ScheduledMediaKind::Video, 96000));
    assert(av.Observe(ScheduledMediaKind::Audio, 96000));
    assert(av.TryCreatePlan(2000000000, plan));
    assert(plan.mediaAnchorSamples == 96000);
    assert(plan.monotonicAnchorNs == 2250000000);

    return 0;
}
