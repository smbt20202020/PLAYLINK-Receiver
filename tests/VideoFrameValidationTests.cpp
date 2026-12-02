#include "decode/VideoFrameValidation.hpp"

#include <iostream>
#include <limits>

int main() {
    using playlink::decode::GetBgraFrameSize;
    bool passed = true;
    std::size_t bytes = 123;

    if (!GetBgraFrameSize(1920, 1080, bytes) || bytes != 1920U * 1080U * 4U) {
        std::cerr << "1080p BGRA size validation failed.\n";
        passed = false;
    }
    if (!GetBgraFrameSize(3840, 2160, bytes) || bytes != 3840U * 2160U * 4U) {
        std::cerr << "UHD BGRA size validation failed.\n";
        passed = false;
    }
    if (GetBgraFrameSize(0, 1080, bytes) || bytes != 0) {
        std::cerr << "Zero width was not rejected.\n";
        passed = false;
    }
    if (GetBgraFrameSize(1920, -1, bytes) || bytes != 0) {
        std::cerr << "Negative height was not rejected.\n";
        passed = false;
    }
    if (GetBgraFrameSize((std::numeric_limits<int>::max)(), 2, bytes)) {
        std::cerr << "Overflowing row stride was not rejected.\n";
        passed = false;
    }
    if (GetBgraFrameSize(20000, 20000, bytes)) {
        std::cerr << "Oversized decoded frame was not rejected.\n";
        passed = false;
    }

    if (!passed) return 1;
    std::cout << "Video frame validation tests passed.\n";
    return 0;
}
