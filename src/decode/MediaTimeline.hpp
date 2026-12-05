#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

namespace playlink::decode {

// Shared 48 kHz presentation timeline for decoded audio and video.
// This is a deterministic clock-mapping primitive, not a real-time output
// thread: callers supply a monotonic clock reading and decide when to wait.
class MediaTimeline {
public:
    static constexpr int64_t kSamplesPerSecond = 48000;
    static constexpr int64_t kNoTimestamp = (std::numeric_limits<int64_t>::min)();

    void Reset() noexcept {
        anchored_ = false;
        mediaAnchorSamples_ = 0;
        monotonicAnchorNs_ = 0;
    }

    bool IsAnchored() const noexcept { return anchored_; }

    // Establish a caller-selected shared A/V anchor after startup readiness.
    bool SetAnchor(int64_t mediaAnchorSamples, int64_t monotonicAnchorNs) noexcept {
        if (mediaAnchorSamples == kNoTimestamp) return false;
        mediaAnchorSamples_ = mediaAnchorSamples;
        monotonicAnchorNs_ = monotonicAnchorNs;
        anchored_ = true;
        return true;
    }

    // Maps a decoded PTS (in 48 kHz samples) to an absolute monotonic deadline.
    // Missing PTS is rejected: callers must not invent timing from packet order.
    // Audio and video using the same PTS receive the same deadline.
    bool ToDeadline(int64_t ptsSamples, int64_t monotonicNowNs,
                    int64_t& deadlineNs) noexcept {
        if (ptsSamples == kNoTimestamp) return false;

        if (!anchored_) {
            mediaAnchorSamples_ = ptsSamples;
            monotonicAnchorNs_ = monotonicNowNs;
            anchored_ = true;
        }

        // Preserve the exact anchor value when the requested PTS is the
        // anchor itself. MSVC's long double is only 64-bit precision, so
        // converting INT64_MAX to floating point rounds it to +2^63.
        // A zero-delta mapping must therefore bypass floating-point math.
        if (ptsSamples == mediaAnchorSamples_) {
            deadlineNs = monotonicAnchorNs_;
            return true;
        }

        const long double sampleDelta =
            static_cast<long double>(ptsSamples) -
            static_cast<long double>(mediaAnchorSamples_);
        const long double candidate =
            static_cast<long double>(monotonicAnchorNs_) +
            sampleDelta * 1000000000.0L /
                static_cast<long double>(kSamplesPerSecond);

        // Use the exclusive +2^63 boundary. On MSVC, long double has the
        // same precision as double, so INT64_MAX rounds up to +2^63 when
        // converted to floating point. Comparing against a converted
        // INT64_MAX would therefore permit an out-of-range integer cast.
        const long double minValue =
            static_cast<long double>((std::numeric_limits<int64_t>::min)());
        const long double maxExclusive = -minValue;
        if (!std::isfinite(candidate) || candidate < minValue ||
            candidate >= maxExclusive) {
            return false;
        }

        const long double rounded = std::round(candidate);
        if (!std::isfinite(rounded) || rounded < minValue ||
            rounded >= maxExclusive) {
            return false;
        }

        deadlineNs = static_cast<int64_t>(rounded);
        return true;
    }

private:
    bool anchored_ = false;
    int64_t mediaAnchorSamples_ = 0;
    int64_t monotonicAnchorNs_ = 0;
};

} // namespace playlink::decode
