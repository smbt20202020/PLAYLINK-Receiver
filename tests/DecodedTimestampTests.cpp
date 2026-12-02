#include "decode/DecodedTimestamp.hpp"

#include <cstdint>
#include <iostream>

int main() {
    using playlink::decode::kNoMediaTimestamp;
    using playlink::decode::ResolveDecodedTimestamp;
    constexpr int64_t bestEffort = 90000;
    constexpr int64_t framePts = 91000;
    constexpr int64_t packetPts = 92000;

    if (ResolveDecodedTimestamp(bestEffort, framePts, packetPts, true) != bestEffort) return 1;
    if (ResolveDecodedTimestamp(kNoMediaTimestamp, framePts, packetPts, true) != framePts) return 2;
    if (ResolveDecodedTimestamp(kNoMediaTimestamp, kNoMediaTimestamp, packetPts, true) != packetPts) return 3;
    if (ResolveDecodedTimestamp(kNoMediaTimestamp, kNoMediaTimestamp, packetPts, false) != kNoMediaTimestamp) return 4;
    if (ResolveDecodedTimestamp(0, framePts, packetPts, true) != 0) return 5;

    std::cout << "Decoded timestamp tests passed.\n";
    return 0;
}
