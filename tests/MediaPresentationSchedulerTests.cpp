#include "decode/MediaPresentationScheduler.hpp"
#include <cassert>
#include <cstdint>
#include <limits>
using playlink::decode::MediaPresentationScheduler;
using playlink::decode::MediaSchedulePlan;
using playlink::decode::ScheduledMediaKind;
int main() {
    constexpr int64_t noPts = (std::numeric_limits<int64_t>::min)();
    MediaPresentationScheduler scheduler(true, true, 250000000);
    MediaSchedulePlan plan; int64_t deadline = 0;
    assert(scheduler.IsValid() && !scheduler.IsStarted());
    assert(!scheduler.Observe(ScheduledMediaKind::Video, noPts));
    assert(!scheduler.TryStart(1000000000, plan));
    assert(scheduler.Observe(ScheduledMediaKind::Video, 48000));
    assert(!scheduler.TryStart(1000000000, plan));
    assert(scheduler.Observe(ScheduledMediaKind::Audio, 24000));
    assert(scheduler.TryStart(1000000000, plan));
    assert(scheduler.IsStarted());
    assert(plan.mediaAnchorSamples == 24000 && plan.monotonicAnchorNs == 1250000000);
    assert(scheduler.DeadlineFor(24000, deadline) && deadline == 1250000000);
    assert(scheduler.DeadlineFor(48000, deadline) && deadline == 1750000000);
    assert(scheduler.DeadlineFor(72000, deadline) && deadline == 2250000000);
    MediaSchedulePlan repeated;
    assert(scheduler.TryStart(9000000000, repeated));
    assert(repeated.mediaAnchorSamples == plan.mediaAnchorSamples);
    assert(repeated.monotonicAnchorNs == plan.monotonicAnchorNs);
    assert(!scheduler.DeadlineFor(noPts, deadline));
    assert(scheduler.DeadlineFor(0, deadline) && deadline == 750000000);
    scheduler.Reset();
    assert(!scheduler.IsStarted() && !scheduler.DeadlineFor(48000, deadline));
    assert(!scheduler.TryStart(3000000000, plan));
    assert(scheduler.Observe(ScheduledMediaKind::Video, -48000));
    assert(scheduler.Observe(ScheduledMediaKind::Audio, -24000));
    assert(scheduler.TryStart(3000000000, plan));
    assert(plan.mediaAnchorSamples == -48000 && plan.monotonicAnchorNs == 3250000000);
    assert(scheduler.DeadlineFor(-24000, deadline) && deadline == 3750000000);
    return 0;
}
