#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

namespace playlink::decode {

struct AudioClockSnapshot {
    uint64_t devicePosition = 0;
    // Device-clock position corresponding to mediaAnchorSamples.
    // IAudioClock positions are not guaranteed to start at zero.
    uint64_t deviceAnchorPosition = 0;
    uint64_t qpcPosition100ns = 0;
    uint64_t deviceFrequency = 0;
    double effectiveFrequency = 0.0;
    uint64_t qpcFrequency = 0;
    int64_t mediaAnchorSamples = (std::numeric_limits<int64_t>::min)();
    int64_t publishedSteadyNs = 0;
};

// Estimates the device clock's observed rate from correlated device-position
// and QPC readings. A half-second window filters short-term measurement jitter.
class AudioClockRateEstimator {
public:
    void Reset() noexcept {
        hasBaseline_ = false;
        hasMeasuredFrequency_ = false;
        baselinePosition_ = 0;
        baselineQpc100ns_ = 0;
        measuredFrequency_ = 0.0;
    }

    bool Observe(uint64_t devicePosition, uint64_t qpcPosition100ns,
                 uint64_t nominalFrequency) noexcept {
        if (nominalFrequency == 0 || qpcPosition100ns == 0) return false;
        if (!hasBaseline_) {
            SetBaseline(devicePosition, qpcPosition100ns);
            return false;
        }
        if (qpcPosition100ns <= baselineQpc100ns_ ||
            devicePosition < baselinePosition_) {
            Reset();
            SetBaseline(devicePosition, qpcPosition100ns);
            return false;
        }

        const uint64_t elapsed100ns = qpcPosition100ns - baselineQpc100ns_;
        if (elapsed100ns < 5000000ULL) return false;

        const uint64_t elapsedDeviceTicks = devicePosition - baselinePosition_;
        SetBaseline(devicePosition, qpcPosition100ns);
        if (elapsedDeviceTicks == 0) {
            hasMeasuredFrequency_ = false;
            measuredFrequency_ = 0.0;
            return false;
        }

        const long double observedFrequency =
            static_cast<long double>(elapsedDeviceTicks) * 10000000.0L /
            static_cast<long double>(elapsed100ns);
        const long double nominal = static_cast<long double>(nominalFrequency);
        if (!std::isfinite(observedFrequency) ||
            observedFrequency < nominal * 0.98L ||
            observedFrequency > nominal * 1.02L) {
            hasMeasuredFrequency_ = false;
            measuredFrequency_ = 0.0;
            return false;
        }

        if (hasMeasuredFrequency_) {
            measuredFrequency_ = measuredFrequency_ * 0.75 +
                                 static_cast<double>(observedFrequency) * 0.25;
        } else {
            measuredFrequency_ = static_cast<double>(observedFrequency);
            hasMeasuredFrequency_ = true;
        }
        return true;
    }

    bool HasMeasuredFrequency() const noexcept { return hasMeasuredFrequency_; }

    double GetEffectiveFrequency(uint64_t nominalFrequency) const noexcept {
        return hasMeasuredFrequency_ && std::isfinite(measuredFrequency_) &&
                       measuredFrequency_ > 0.0
            ? measuredFrequency_ : static_cast<double>(nominalFrequency);
    }

private:
    void SetBaseline(uint64_t position, uint64_t qpc100ns) noexcept {
        baselinePosition_ = position;
        baselineQpc100ns_ = qpc100ns;
        hasBaseline_ = true;
    }

    bool hasBaseline_ = false;
    bool hasMeasuredFrequency_ = false;
    uint64_t baselinePosition_ = 0;
    uint64_t baselineQpc100ns_ = 0;
    double measuredFrequency_ = 0.0;
};

// Maps a media PTS to steady-clock nanoseconds using the audio device clock.
// QPC readings are converted to elapsed time relative to steadyNowNs, so the
// implementation does not assume that the two clocks share an epoch.
inline bool TryMapAudioClockDeadline(const AudioClockSnapshot& snapshot,
                                     int64_t ptsSamples,
                                     uint64_t qpcCounterNow,
                                     int64_t steadyNowNs,
                                     int64_t& deadlineSteadyNs) noexcept {
    deadlineSteadyNs = 0;
    if (ptsSamples == (std::numeric_limits<int64_t>::min)() ||
        snapshot.mediaAnchorSamples == (std::numeric_limits<int64_t>::min)() ||
        snapshot.deviceFrequency == 0 || snapshot.qpcFrequency == 0 ||
        snapshot.qpcPosition100ns == 0 ||
        !std::isfinite(snapshot.effectiveFrequency) ||
        snapshot.effectiveFrequency <= 0.0) {
        return false;
    }

    constexpr long double kSamplesPerSecond = 48000.0L;
    constexpr long double kHundredNsPerSecond = 10000000.0L;
    const long double mediaDelta =
        static_cast<long double>(ptsSamples) -
        static_cast<long double>(snapshot.mediaAnchorSamples);
    const long double targetDevicePosition =
        static_cast<long double>(snapshot.deviceAnchorPosition) +
        mediaDelta * static_cast<long double>(snapshot.deviceFrequency) /
            kSamplesPerSecond;
    const long double devicePositionDelta =
        targetDevicePosition - static_cast<long double>(snapshot.devicePosition);
    const long double targetQpc100ns =
        static_cast<long double>(snapshot.qpcPosition100ns) +
        devicePositionDelta * kHundredNsPerSecond /
            static_cast<long double>(snapshot.effectiveFrequency);
    const long double currentQpc100ns =
        static_cast<long double>(qpcCounterNow) * kHundredNsPerSecond /
        static_cast<long double>(snapshot.qpcFrequency);
    const long double candidate =
        static_cast<long double>(steadyNowNs) +
        (targetQpc100ns - currentQpc100ns) * 100.0L;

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
    deadlineSteadyNs = static_cast<int64_t>(rounded);
    return true;
}

} // namespace playlink::decode
