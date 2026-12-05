#include "decode/AudioSampleBuffer.hpp"

#include <cstddef>
#include <vector>

int main() {
    std::vector<float> samples{1, 2, 3, 4, 5, 11, 12, 13, 14, 15};
    if (!playlink::decode::CompactPlanarFloatSamples(samples, 5, 3)) return 1;
    const std::vector<float> expected{1, 2, 3, 11, 12, 13};
    if (samples != expected) return 2;

    std::vector<float> empty{1, 2, 3, 4};
    if (!playlink::decode::CompactPlanarFloatSamples(empty, 2, 0)) return 3;
    if (!empty.empty()) return 4;

    std::vector<float> invalid{1, 2, 3};
    if (playlink::decode::CompactPlanarFloatSamples(invalid, 2, 2)) return 5;
    if (playlink::decode::CompactPlanarFloatSamples(invalid, 2, 3)) return 6;
    return 0;
}
