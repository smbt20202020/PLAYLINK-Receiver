#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

namespace playlink::decode {

constexpr int64_t kNoResampledAudioTimestamp =
    (std::numeric_limits<int64_t>::min)();

// swresample may emit samples buffered from earlier decoded frames together
// with samples from the current frame. Move the output start PTS backwards by
// the input-domain delay so the first emitted sample retains its true time.
inline bool ResolveResampledAudioStartPts(int64_t decodedFramePtsSamples,
                                          int64_t resamplerDelayInputSamples,
                                          int inputSampleRate,
                                          int64_t& outputPtsSamples) noexcept {
    outputPtsSamples = kNoResampledAudioTimestamp;
    if (decodedFramePtsSamples == kNoResampledAudioTimestamp ||
        resamplerDelayInputSamples < 0 || inputSampleRate <= 0) {
        return false;
    }

    const long double delayOutputSamples =
        static_cast<long double>(resamplerDelayInputSamples) * 48000.0L /
        static_cast<long double>(inputSampleRate);
    if (!std::isfinite(delayOutputSamples) || delayOutputSamples < 0.0L ||
        delayOutputSamples >
            static_cast<long double>((std::numeric_limits<int64_t>::max)())) {
        return false;
    }

    const int64_t delay = static_cast<int64_t>(std::round(delayOutputSamples));
    const int64_t minValue = (std::numeric_limits<int64_t>::min)();
    if (decodedFramePtsSamples < minValue + delay) return false;

    const int64_t adjusted = decodedFramePtsSamples - delay;
    if (adjusted == kNoResampledAudioTimestamp) return false;
    outputPtsSamples = adjusted;
    return true;
}

} // namespace playlink::decode
