#include "decode/DecodedTimestamp.hpp"

#include <cstdint>
#include <iostream>
#include <limits>

int main() {
    using playlink::decode::kNoMediaTimestamp;
    using playlink::decode::ResolveDecodedTimestamp;

    constexpr int64_t bestEffort = 90000;
    constexpr int64_t framePts = 91000;

    if (ResolveDecodedTimestamp(bestEffort, framePts) != bestEffort) return 1;
    if (ResolveDecodedTimestamp(kNoMediaTimestamp, framePts) != framePts) return 2;
    if (ResolveDecodedTimestamp(kNoMediaTimestamp, kNoMediaTimestamp) != kNoMediaTimestamp) return 3;
    if (ResolveDecodedTimestamp(0, framePts) != 0) return 4;
    if (ResolveDecodedTimestamp(-90000, framePts) != -90000) return 5;

    // A missing decoded-frame timestamp must remain missing even when a
    // preceding packet had a valid PTS: reordered codecs can emit delayed
    // frames whose originating packet is not the most recently accepted one.
    if (ResolveDecodedTimestamp(kNoMediaTimestamp, kNoMediaTimestamp) == 0) return 6;

    std::cout << "Decoded timestamp tests passed.\n";
    return 0;
}
