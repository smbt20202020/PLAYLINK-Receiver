#include "decode/MediaTimeline.hpp"

#include <cstdint>
#include <iostream>
#include <limits>

int main() {
    using playlink::decode::MediaTimeline;

    MediaTimeline timeline;
    int64_t deadline = 0;

    // Missing timestamps must not establish the shared clock anchor.
    if (timeline.ToDeadline(MediaTimeline::kNoTimestamp, 1000000000, deadline)) return 1;
    if (timeline.IsAnchored()) return 2;

    // The first valid audio or video timestamp establishes the monotonic anchor.
    if (!timeline.ToDeadline(90000, 5000000000LL, deadline)) return 3;
    if (deadline != 5000000000LL || !timeline.IsAnchored()) return 4;

    // Equal audio/video PTS values map to exactly the same presentation deadline,
    // regardless of when the second stream's decoded frame becomes available.
    if (!timeline.ToDeadline(90000, 9000000000LL, deadline)) return 5;
    if (deadline != 5000000000LL) return 6;

    // The common clock uses 48,000 samples per second.
    if (!timeline.ToDeadline(138000, 9000000000LL, deadline)) return 7;
    if (deadline != 6000000000LL) return 8;
    if (!timeline.ToDeadline(114000, 9000000000LL, deadline)) return 9;
    if (deadline != 5500000000LL) return 10;

    // Signed PTS values remain valid and are mapped relative to the same anchor.
    if (!timeline.ToDeadline(42000, 9000000000LL, deadline)) return 11;
    if (deadline != 4000000000LL) return 12;

    // Reset on reconnect starts a fresh media-to-monotonic mapping.
    timeline.Reset();
    if (timeline.IsAnchored()) return 13;
    if (!timeline.ToDeadline(-48000, 7000000000LL, deadline)) return 14;
    if (deadline != 7000000000LL) return 15;
    if (!timeline.ToDeadline(0, 0, deadline)) return 16;
    if (deadline != 8000000000LL) return 17;

    // Reject arithmetic overflow rather than returning a wrapped deadline.
    timeline.Reset();
    if (!timeline.ToDeadline(0, (std::numeric_limits<int64_t>::max)(), deadline)) return 18;
    if (timeline.ToDeadline((std::numeric_limits<int64_t>::max)(),
                            (std::numeric_limits<int64_t>::max)(), deadline)) return 19;

    // A one-sample delta must not overflow a monotonic anchor near INT64_MAX.
    timeline.Reset();
    if (!timeline.SetAnchor(0, (std::numeric_limits<int64_t>::max)() - 10000)) return 20;
    if (timeline.ToDeadline(1, 0, deadline)) return 21;

    // The corresponding negative boundary must be rejected as well.
    timeline.Reset();
    if (!timeline.SetAnchor(0, (std::numeric_limits<int64_t>::min)() + 10000)) return 22;
    if (timeline.ToDeadline(-1, 0, deadline)) return 23;

    std::cout << "Media timeline tests passed.\n";
    return 0;
}
