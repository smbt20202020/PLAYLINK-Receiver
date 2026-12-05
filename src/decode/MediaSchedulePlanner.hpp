#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace playlink::decode {

enum class ScheduledMediaKind { Video, Audio };

struct MediaSchedulePlan {
    int64_t mediaAnchorSamples = (std::numeric_limits<int64_t>::min)();
    int64_t monotonicAnchorNs = 0;
};

// Startup-only A/V scheduling policy. The caller must retain the first
// decoded frame from each expected track while waiting for this plan.
// Once every expected track has supplied a valid 48 kHz PTS, the earliest
// first PTS becomes the common media anchor and is scheduled after an
// explicit caller-configured prebuffer lead. No lead is silently guessed.
class MediaSchedulePlanner {
public:
    static constexpr int64_t kNoTimestamp =
        (std::numeric_limits<int64_t>::min)();

    MediaSchedulePlanner(bool expectVideo, bool expectAudio,
                         int64_t startupLeadNs) noexcept
        : expectVideo_(expectVideo), expectAudio_(expectAudio),
          startupLeadNs_(startupLeadNs) {}

    bool IsValid() const noexcept {
        return startupLeadNs_ >= 0 && (expectVideo_ || expectAudio_);
    }

    bool HasAllExpectedTimestamps() const noexcept {
        return IsValid() && (started_ ||
            ((!expectVideo_ || hasVideoPts_) && (!expectAudio_ || hasAudioPts_)));
    }

    bool Observe(ScheduledMediaKind kind, int64_t ptsSamples) noexcept {
        if (!IsValid() || started_ || ptsSamples == kNoTimestamp) return false;
        if (kind == ScheduledMediaKind::Video) {
            if (!expectVideo_) return false;
            if (!hasVideoPts_) {
                firstVideoPts_ = ptsSamples;
                hasVideoPts_ = true;
            }
            return true;
        }
        if (!expectAudio_) return false;
        if (!hasAudioPts_) {
            firstAudioPts_ = ptsSamples;
            hasAudioPts_ = true;
        }
        return true;
    }

    bool TryCreatePlan(int64_t monotonicNowNs,
                       MediaSchedulePlan& outPlan) noexcept {
        outPlan = {};
        if (!IsValid()) return false;
        if (started_) {
            outPlan = plan_;
            return true;
        }
        if (!HasAllExpectedTimestamps()) return false;

        const int64_t mediaAnchor = expectVideo_ && expectAudio_
            ? (std::min)(firstVideoPts_, firstAudioPts_)
            : (expectVideo_ ? firstVideoPts_ : firstAudioPts_);
        const int64_t maxValue = (std::numeric_limits<int64_t>::max)();
        if (monotonicNowNs > maxValue - startupLeadNs_) return false;

        plan_.mediaAnchorSamples = mediaAnchor;
        plan_.monotonicAnchorNs = monotonicNowNs + startupLeadNs_;
        started_ = true;
        outPlan = plan_;
        return true;
    }

    void Reset() noexcept {
        hasVideoPts_ = false;
        hasAudioPts_ = false;
        firstVideoPts_ = 0;
        firstAudioPts_ = 0;
        started_ = false;
        plan_ = {};
    }

    bool IsStarted() const noexcept { return started_; }

private:
    bool expectVideo_ = false;
    bool expectAudio_ = false;
    int64_t startupLeadNs_ = 0;
    bool hasVideoPts_ = false;
    bool hasAudioPts_ = false;
    int64_t firstVideoPts_ = 0;
    int64_t firstAudioPts_ = 0;
    bool started_ = false;
    MediaSchedulePlan plan_{};
};

} // namespace playlink::decode
