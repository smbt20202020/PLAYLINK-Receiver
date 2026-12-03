#include "decode/MediaPresentationScheduler.hpp"

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (false)
#include <cstdint>
#include <limits>
using playlink::decode::MediaPresentationScheduler;
using playlink::decode::MediaSchedulePlan;
using playlink::decode::ScheduledMediaKind;
int main() {
    constexpr int64_t noPts = (std::numeric_limits<int64_t>::min)();
    MediaPresentationScheduler scheduler(true, true, 250000000);
    MediaSchedulePlan plan; int64_t deadline = 0;
    CHECK(scheduler.IsValid() && !scheduler.IsStarted());
    CHECK(!scheduler.HasAllExpectedTimestamps());
    CHECK(!scheduler.Observe(ScheduledMediaKind::Video, noPts));
    CHECK(!scheduler.TryStart(1000000000, plan));
    CHECK(scheduler.Observe(ScheduledMediaKind::Video, 48000));
    CHECK(!scheduler.HasAllExpectedTimestamps());
    CHECK(!scheduler.TryStart(1000000000, plan));
    CHECK(scheduler.Observe(ScheduledMediaKind::Audio, 24000));
    CHECK(scheduler.HasAllExpectedTimestamps());
    CHECK(scheduler.TryStart(1000000000, plan));
    CHECK(scheduler.IsStarted());
    CHECK(plan.mediaAnchorSamples == 24000 && plan.monotonicAnchorNs == 1250000000);
    CHECK(scheduler.DeadlineFor(24000, deadline) && deadline == 1250000000);
    CHECK(scheduler.DeadlineFor(48000, deadline) && deadline == 1750000000);
    CHECK(scheduler.DeadlineFor(72000, deadline) && deadline == 2250000000);
    MediaSchedulePlan repeated;
    CHECK(scheduler.TryStart(9000000000, repeated));
    CHECK(repeated.mediaAnchorSamples == plan.mediaAnchorSamples);
    CHECK(repeated.monotonicAnchorNs == plan.monotonicAnchorNs);
    CHECK(!scheduler.DeadlineFor(noPts, deadline));
    CHECK(scheduler.DeadlineFor(0, deadline) && deadline == 750000000);
    scheduler.Reset();
    CHECK(!scheduler.IsStarted() && !scheduler.HasAllExpectedTimestamps());
    CHECK(!scheduler.DeadlineFor(48000, deadline));
    CHECK(!scheduler.TryStart(3000000000, plan));
    CHECK(scheduler.Observe(ScheduledMediaKind::Video, -48000));
    CHECK(scheduler.Observe(ScheduledMediaKind::Audio, -24000));
    CHECK(scheduler.TryStart(3000000000, plan));
    CHECK(plan.mediaAnchorSamples == -48000 && plan.monotonicAnchorNs == 3250000000);
    CHECK(scheduler.DeadlineFor(-24000, deadline) && deadline == 3750000000);
    return 0;
}
