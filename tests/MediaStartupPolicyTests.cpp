#include "decode/MediaStartupPolicy.hpp"

#include <cstdio>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "CHECK failed at line %d: %s\\n", __LINE__, #condition); \
    return __LINE__; \
} } while (false)

#include <cstddef>
#include <cstdint>
#include <limits>

int main() {
    using playlink::decode::ShouldFallbackToVideoOnly;
    using playlink::decode::StartupBufferWouldExceedLimits;
    using playlink::decode::HasMinimumAudioPrebuffer;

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

    // Audio startup waits for the full prebuffer, including the exact boundary.
    CHECK(!HasMinimumAudioPrebuffer(0, 11999, 12000));
    CHECK(HasMinimumAudioPrebuffer(10000, 2000, 12000));
    CHECK(HasMinimumAudioPrebuffer(12000, 0, 12000));
    CHECK(HasMinimumAudioPrebuffer(
        (std::numeric_limits<std::size_t>::max)(), 0,
        (std::numeric_limits<std::size_t>::max)()));

    // The frame-count limit is enforced at capacity.
    CHECK(!StartupBufferWouldExceedLimits(0, 0, 1, 256, 1024));
    CHECK(!StartupBufferWouldExceedLimits(255, 100, 1, 256, 1024));
    CHECK(StartupBufferWouldExceedLimits(256, 100, 1, 256, 1024));

    // The byte limit permits an exact fit but rejects the next byte.
    CHECK(!StartupBufferWouldExceedLimits(1, 512, 512, 256, 1024));
    CHECK(StartupBufferWouldExceedLimits(1, 512, 513, 256, 1024));
    CHECK(!StartupBufferWouldExceedLimits(1, 1024, 0, 256, 1024));

    // Invalid/overflowed accounting is rejected safely.
    CHECK(StartupBufferWouldExceedLimits(0, 0, 1, 0, 1024));
    CHECK(StartupBufferWouldExceedLimits(0, 0, 1, 256, 0));
    CHECK(StartupBufferWouldExceedLimits(0, 1025, 0, 256, 1024));
    CHECK(StartupBufferWouldExceedLimits(
        0, (std::numeric_limits<std::size_t>::max)(), 1, 256,
        (std::numeric_limits<std::size_t>::max)()));
    return 0;
}
