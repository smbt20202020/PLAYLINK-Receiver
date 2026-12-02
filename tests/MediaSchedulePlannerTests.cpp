#include "decode/MediaSchedulePlanner.hpp"

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (false)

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
    CHECK(!av.Observe(ScheduledMediaKind::Video, noPts));
    CHECK(!av.TryCreatePlan(1000000000, plan));
    CHECK(av.Observe(ScheduledMediaKind::Video, 48000));
    CHECK(!av.TryCreatePlan(1000000000, plan));
    CHECK(av.Observe(ScheduledMediaKind::Audio, 24000));
    CHECK(av.TryCreatePlan(1000000000, plan));
    CHECK(plan.mediaAnchorSamples == 24000);
    CHECK(plan.monotonicAnchorNs == 1250000000);
    CHECK(av.IsStarted());

    // The resulting plan is stable and later observations cannot move it.
    MediaSchedulePlan repeated;
    CHECK(av.TryCreatePlan(9000000000, repeated));
    CHECK(repeated.mediaAnchorSamples == plan.mediaAnchorSamples);
    CHECK(repeated.monotonicAnchorNs == plan.monotonicAnchorNs);
    CHECK(!av.Observe(ScheduledMediaKind::Audio, 30000));

    // Video-only streams can start without waiting for an audio track.
    MediaSchedulePlanner videoOnly(true, false, 0);
    CHECK(videoOnly.Observe(ScheduledMediaKind::Video, 0));
    CHECK(videoOnly.TryCreatePlan(700, plan));
    CHECK(plan.mediaAnchorSamples == 0);
    CHECK(plan.monotonicAnchorNs == 700);

    // Negative timestamps are valid, and audio-only planning is supported
    // for deterministic policy tests even though the current receiver needs video.
    MediaSchedulePlanner audioOnly(false, true, 10);
    CHECK(audioOnly.Observe(ScheduledMediaKind::Audio, -48000));
    CHECK(audioOnly.TryCreatePlan(100, plan));
    CHECK(plan.mediaAnchorSamples == -48000);
    CHECK(plan.monotonicAnchorNs == 110);

    // Invalid configurations and overflow are rejected without starting.
    MediaSchedulePlanner neither(false, false, 0);
    CHECK(!neither.IsValid());
    CHECK(!neither.TryCreatePlan(0, plan));

    MediaSchedulePlanner invalidLead(true, false, -1);
    CHECK(!invalidLead.IsValid());

    MediaSchedulePlanner overflow(true, false, 1);
    CHECK(overflow.Observe(ScheduledMediaKind::Video, 1));
    CHECK(!overflow.TryCreatePlan((std::numeric_limits<int64_t>::max)(), plan));
    CHECK(!overflow.IsStarted());

    // Reconnect resets first-track observations and requires fresh timestamps.
    av.Reset();
    CHECK(!av.IsStarted());
    CHECK(!av.TryCreatePlan(2000000000, plan));
    CHECK(av.Observe(ScheduledMediaKind::Video, 96000));
    CHECK(av.Observe(ScheduledMediaKind::Audio, 96000));
    CHECK(av.TryCreatePlan(2000000000, plan));
    CHECK(plan.mediaAnchorSamples == 96000);
    CHECK(plan.monotonicAnchorNs == 2250000000);

    return 0;
}
