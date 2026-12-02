#pragma once

#include <cstdint>
#include <limits>

namespace playlink::decode {

// FFmpeg's AV_NOPTS_VALUE is the minimum signed 64-bit value.
constexpr int64_t kNoMediaTimestamp = (std::numeric_limits<int64_t>::min)();

// Only timestamps attached to the decoded frame are safe presentation
// timestamps. A packet PTS cannot be assigned to an arbitrary delayed frame:
// codecs may reorder frames, so the most recently accepted packet may belong
// to a different picture. Preserve missing timestamps rather than inventing
// timing that could cause an A/V sync error.
constexpr int64_t ResolveDecodedTimestamp(int64_t bestEffortPts, int64_t framePts) {
    if (bestEffortPts != kNoMediaTimestamp) return bestEffortPts;
    if (framePts != kNoMediaTimestamp) return framePts;
    return kNoMediaTimestamp;
}

} // namespace playlink::decode
