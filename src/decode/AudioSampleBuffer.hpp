#pragma once

#include <cstddef>
#include <cstring>
#include <vector>

namespace playlink::decode {

// swr_convert writes each planar channel at the caller-provided plane offset.
// Compact channel 1 from the original capacity offset to the converted sample
// count so consumers can address planes as [0, sampleCount) and
// [sampleCount, 2 * sampleCount).
inline bool CompactPlanarFloatSamples(std::vector<float>& samples,
                                      std::size_t capacity,
                                      std::size_t converted) {
    if (converted > capacity || capacity > samples.size() / 2U) {
        return false;
    }
    if (converted > 0) {
        std::memmove(samples.data() + converted,
                     samples.data() + capacity,
                     converted * sizeof(float));
    }
    samples.resize(converted * 2U);
    return true;
}

} // namespace playlink::decode
