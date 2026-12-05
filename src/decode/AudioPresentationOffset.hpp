#pragma once

#include <cstdint>
#include <limits>

namespace playlink::decode {

// Calculate the number of leading silent 48 kHz sample frames needed to align
// the first queued audio sample with the shared A/V media anchor.
inline bool TryGetAudioSilenceFrames(int64_t mediaAnchorSamples,
                                     int64_t firstAudioPtsSamples,
                                     uint64_t& silenceFrames) noexcept {
    silenceFrames = 0;
    if (firstAudioPtsSamples < mediaAnchorSamples) return false;

    const int64_t maxTimestamp = (std::numeric_limits<int64_t>::max)();
    if (mediaAnchorSamples < 0 &&
        firstAudioPtsSamples > maxTimestamp + mediaAnchorSamples) {
        return false;
    }

    silenceFrames = static_cast<uint64_t>(firstAudioPtsSamples - mediaAnchorSamples);
    return true;
}

// Consume the portion of a render request that must remain silent before
// the first queued audio sample reaches the shared presentation anchor.
inline uint64_t ConsumeLeadingAudioSilenceFrames(uint64_t& remainingFrames,
                                                 uint64_t requestedFrames) noexcept {
    const uint64_t silentFrames =
        requestedFrames < remainingFrames ? requestedFrames : remainingFrames;
    remainingFrames -= silentFrames;
    return silentFrames;
}

} // namespace playlink::decode
