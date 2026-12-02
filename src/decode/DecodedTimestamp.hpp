#pragma once

#include <cstdint>
#include <limits>

namespace playlink::decode {

// FFmpeg's AV_NOPTS_VALUE is the minimum signed 64-bit value.
constexpr int64_t kNoMediaTimestamp = (std::numeric_limits<int64_t>::min)();

// Prefer decoded-frame timestamps; use the accepted packet timestamp only
// when the decoder did not provide presentation metadata.
constexpr int64_t ResolveDecodedTimestamp(int64_t bestEffortPts, int64_t framePts,
                                          int64_t packetPts, bool hasPacketPts) {
    if (bestEffortPts != kNoMediaTimestamp) return bestEffortPts;
    if (framePts != kNoMediaTimestamp) return framePts;
    return hasPacketPts ? packetPts : kNoMediaTimestamp;
}

} // namespace playlink::decode
