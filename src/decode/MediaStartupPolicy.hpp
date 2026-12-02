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

constexpr bool StartupBufferLimitReached(std::size_t bufferedItems,
                                         std::size_t maximumItems) noexcept {
    return maximumItems == 0 || bufferedItems >= maximumItems;
}

} // namespace playlink::decode
