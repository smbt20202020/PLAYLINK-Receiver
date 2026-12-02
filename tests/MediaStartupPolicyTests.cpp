#include "decode/MediaStartupPolicy.hpp"

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (false)

#include <cstddef>
#include <cstdint>
#include <limits>

int main() {
    using playlink::decode::ShouldFallbackToVideoOnly;
    using playlink::decode::StartupBufferLimitReached;

    constexpr int64_t timeout = 2000000000LL;

    // Audio-enabled startup must wait until the full timeout has elapsed.
    CHECK(!ShouldFallbackToVideoOnly(true, 0, timeout));
    CHECK(!ShouldFallbackToVideoOnly(true, timeout - 1, timeout));
    CHECK(ShouldFallbackToVideoOnly(true, timeout, timeout));
    CHECK(ShouldFallbackToVideoOnly(true, timeout + 1, timeout));

    // Video-only sources never wait for an audio timestamp.
    CHECK(!ShouldFallbackToVideoOnly(false, timeout * 2, timeout));

    // Invalid timing values cannot cause an accidental degraded start.
    CHECK(!ShouldFallbackToVideoOnly(true, -1, timeout));
    CHECK(!ShouldFallbackToVideoOnly(true, timeout, -1));
    CHECK(!ShouldFallbackToVideoOnly(true, 0,
                                     (std::numeric_limits<int64_t>::max)()));

    // The buffer limit is reached exactly at capacity, never before.
    CHECK(!StartupBufferLimitReached(0, 256));
    CHECK(!StartupBufferLimitReached(255, 256));
    CHECK(StartupBufferLimitReached(256, 256));
    CHECK(StartupBufferLimitReached(257, 256));

    // A zero-capacity buffer cannot accept any item.
    CHECK(StartupBufferLimitReached(0, 0));
    CHECK(StartupBufferLimitReached(1, 0));

    // The largest representable size is handled without arithmetic overflow.
    CHECK(!StartupBufferLimitReached(
        (std::numeric_limits<std::size_t>::max)() - 1,
        (std::numeric_limits<std::size_t>::max)()));
    CHECK(StartupBufferLimitReached(
        (std::numeric_limits<std::size_t>::max)(),
        (std::numeric_limits<std::size_t>::max)()));
    return 0;
}
