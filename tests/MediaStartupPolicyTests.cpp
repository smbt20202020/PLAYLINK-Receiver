#include "decode/MediaStartupPolicy.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>

int main() {
    using playlink::decode::ShouldFallbackToVideoOnly;
    using playlink::decode::StartupBufferLimitReached;

    constexpr int64_t timeout = 2000000000LL;

    // Audio-enabled startup must wait until the full timeout has elapsed.
    assert(!ShouldFallbackToVideoOnly(true, 0, timeout));
    assert(!ShouldFallbackToVideoOnly(true, timeout - 1, timeout));
    assert(ShouldFallbackToVideoOnly(true, timeout, timeout));
    assert(ShouldFallbackToVideoOnly(true, timeout + 1, timeout));

    // Video-only sources never wait for an audio timestamp.
    assert(!ShouldFallbackToVideoOnly(false, timeout * 2, timeout));

    // Invalid timing values cannot cause an accidental degraded start.
    assert(!ShouldFallbackToVideoOnly(true, -1, timeout));
    assert(!ShouldFallbackToVideoOnly(true, timeout, -1));
    assert(!ShouldFallbackToVideoOnly(true, 0,
                                     (std::numeric_limits<int64_t>::max)()));

    // The buffer limit is reached exactly at capacity, never before.
    assert(!StartupBufferLimitReached(0, 256));
    assert(!StartupBufferLimitReached(255, 256));
    assert(StartupBufferLimitReached(256, 256));
    assert(StartupBufferLimitReached(257, 256));

    // A zero-capacity buffer cannot accept any item.
    assert(StartupBufferLimitReached(0, 0));
    assert(StartupBufferLimitReached(1, 0));

    // The largest representable size is handled without arithmetic overflow.
    assert(!StartupBufferLimitReached(
        (std::numeric_limits<std::size_t>::max)() - 1,
        (std::numeric_limits<std::size_t>::max)()));
    assert(StartupBufferLimitReached(
        (std::numeric_limits<std::size_t>::max)(),
        (std::numeric_limits<std::size_t>::max)()));
    return 0;
}
