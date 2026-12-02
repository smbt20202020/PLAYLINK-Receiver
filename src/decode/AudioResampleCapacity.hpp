#pragma once

#include <cstdint>
#include <limits>

namespace playlink::decode {

inline bool TryGetResampleInputSampleCount(int64_t delaySamples,
                                           int frameSamples,
                                           int64_t& outSamples) {
    outSamples = 0;
    if (delaySamples < 0 || frameSamples <= 0 ||
        delaySamples > (std::numeric_limits<int64_t>::max)() - frameSamples) {
        return false;
    }
    outSamples = delaySamples + frameSamples;
    return true;
}

inline bool TryNarrowResampleCapacity(int64_t capacity64,
                                      int maximumCapacity,
                                      int& outCapacity) {
    outCapacity = 0;
    if (capacity64 <= 0 || maximumCapacity <= 0 ||
        capacity64 > maximumCapacity ||
        capacity64 > (std::numeric_limits<int>::max)()) {
        return false;
    }
    outCapacity = static_cast<int>(capacity64);
    return true;
}

} // namespace playlink::decode
