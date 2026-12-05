#include "decode/AudioResampleCapacity.hpp"

#include <cstdint>
#include <iostream>
#include <limits>

using playlink::decode::TryGetResampleInputSampleCount;
using playlink::decode::TryNarrowResampleCapacity;

int main() {
    int64_t inputSamples = 0;
    if (!TryGetResampleInputSampleCount(441, 1024, inputSamples) ||
        inputSamples != 1465) {
        std::cerr << "Valid resampler delay and frame size were rejected.\n";
        return 1;
    }
    if (TryGetResampleInputSampleCount(-1, 1024, inputSamples)) {
        std::cerr << "Negative resampler delay was accepted.\n";
        return 1;
    }
    if (TryGetResampleInputSampleCount(0, 0, inputSamples)) {
        std::cerr << "Empty decoded audio frame was accepted.\n";
        return 1;
    }
    if (TryGetResampleInputSampleCount(
            (std::numeric_limits<int64_t>::max)(), 1, inputSamples)) {
        std::cerr << "Resampler input sample count overflow was accepted.\n";
        return 1;
    }

    int capacity = 0;
    if (!TryNarrowResampleCapacity(192000, 192000, capacity) ||
        capacity != 192000) {
        std::cerr << "Maximum supported resample capacity was rejected.\n";
        return 1;
    }
    if (TryNarrowResampleCapacity(192001, 192000, capacity)) {
        std::cerr << "Capacity above the configured limit was accepted.\n";
        return 1;
    }
    if (TryNarrowResampleCapacity(
            (std::numeric_limits<int>::max)() + int64_t{1}, 192000, capacity)) {
        std::cerr << "Capacity above INT_MAX was accepted.\n";
        return 1;
    }
    if (TryNarrowResampleCapacity(0, 192000, capacity) ||
        TryNarrowResampleCapacity(-1, 192000, capacity)) {
        std::cerr << "Non-positive resample capacity was accepted.\n";
        return 1;
    }
    std::cout << "Audio resample capacity tests passed.\n";
    return 0;
}
