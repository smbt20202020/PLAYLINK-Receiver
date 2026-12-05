#pragma once
#include "decode/MediaSchedulePlanner.hpp"
#include "decode/MediaTimeline.hpp"
#include <cstdint>
namespace playlink::decode {
// Combines startup readiness and the common 48 kHz media-to-monotonic clock.
// The owner must retain initial decoded frames while waiting for TryStart.
class MediaPresentationScheduler {
public:
    MediaPresentationScheduler(bool expectVideo, bool expectAudio, int64_t startupLeadNs) noexcept
        : planner_(expectVideo, expectAudio, startupLeadNs) {}
    bool IsValid() const noexcept { return planner_.IsValid(); }
    bool IsStarted() const noexcept { return planner_.IsStarted(); }
    bool HasAllExpectedTimestamps() const noexcept {
        return planner_.HasAllExpectedTimestamps();
    }
    bool Observe(ScheduledMediaKind kind, int64_t ptsSamples) noexcept {
        return planner_.Observe(kind, ptsSamples);
    }
    bool TryStart(int64_t monotonicNowNs, MediaSchedulePlan& outPlan) noexcept {
        if (!planner_.TryCreatePlan(monotonicNowNs, outPlan)) return false;
        if (!timeline_.IsAnchored() &&
            !timeline_.SetAnchor(outPlan.mediaAnchorSamples, outPlan.monotonicAnchorNs)) return false;
        return true;
    }
    bool DeadlineFor(int64_t ptsSamples, int64_t& deadlineNs) noexcept {
        return planner_.IsStarted() && timeline_.IsAnchored() &&
               timeline_.ToDeadline(ptsSamples, 0, deadlineNs);
    }
    void Reset() noexcept { planner_.Reset(); timeline_.Reset(); }
private:
    MediaSchedulePlanner planner_;
    MediaTimeline timeline_;
};
} // namespace playlink::decode
