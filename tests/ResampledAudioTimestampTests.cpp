#include "decode/ResampledAudioTimestamp.hpp"

#include <cstdint>
#include <iostream>
#include <limits>

using playlink::decode::ResolveResampledAudioStartPts;
using playlink::decode::kNoResampledAudioTimestamp;

int main() {
    int64_t pts = 0;
    if (!ResolveResampledAudioStartPts(96000, 441, 44100, pts) || pts != 95520) {
        std::cerr << "44.1 kHz resampler delay was not converted to 48 kHz samples.\n";
        return 1;
    }
    if (!ResolveResampledAudioStartPts(48000, 480, 48000, pts) || pts != 47520) {
        std::cerr << "48 kHz resampler delay was not subtracted.\n";
        return 1;
    }
    if (!ResolveResampledAudioStartPts(-100, 0, 48000, pts) || pts != -100) {
        std::cerr << "Negative presentation timestamps were not preserved.\n";
        return 1;
    }
    if (ResolveResampledAudioStartPts(kNoResampledAudioTimestamp, 10, 48000, pts)) {
        std::cerr << "Missing presentation timestamp was incorrectly accepted.\n";
        return 1;
    }
    if (ResolveResampledAudioStartPts(100, -1, 48000, pts)) {
        std::cerr << "Negative resampler delay was incorrectly accepted.\n";
        return 1;
    }
    if (ResolveResampledAudioStartPts(100, 1, 0, pts)) {
        std::cerr << "Invalid input sample rate was incorrectly accepted.\n";
        return 1;
    }
    if (ResolveResampledAudioStartPts(
            (std::numeric_limits<int64_t>::min)() + 1, 1, 48000, pts)) {
        std::cerr << "Timestamp underflow was not rejected.\n";
        return 1;
    }
    std::cout << "Resampled audio timestamp tests passed.\n";
    return 0;
}
