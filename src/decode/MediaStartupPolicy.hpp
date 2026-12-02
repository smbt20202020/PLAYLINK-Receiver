#pragma once

#include <cstddef>
#include <cstdint>

namespace playlink::decode {

// Keep startup timeout and bounded-buffer decisions deterministic and testable.
// Negative elapsed time is treated as not timed out; invalid negative timeout
// values never trigger a video-only fallback.
constexpr bool ShouldFallbackToVideoOnly(bool expectAudio,
                                          int64_t elapsedNs,
                                          int64_t timeoutNs) noexcept {
    return expectAudio && elapsedNs >= 0 && timeoutNs >= 0 &&
           elapsedNs >= timeoutNs;
}

constexpr bool StartupBufferWouldExceedLimits(std::size_t bufferedItems,
                                               std::size_t bufferedBytes,
                                               std::size_t incomingBytes,
                                               std::size_t maximumItems,
                                               std::size_t maximumBytes) noexcept {
    if (maximumItems == 0 || bufferedItems >= maximumItems || maximumBytes == 0 ||
        bufferedBytes > maximumBytes) return true;
    return incomingBytes > maximumBytes - bufferedBytes;
}

} // namespace playlink::decode
