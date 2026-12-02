#pragma once

#include <cstddef>
#include <limits>

namespace playlink::decode {

// Bound decoded BGRA allocations so malformed stream dimensions cannot trigger
// multi-gigabyte allocations. 512 MiB accommodates UHD frames with headroom.
inline constexpr std::size_t kMaxDecodedFrameBytes = 512U * 1024U * 1024U;

inline bool GetBgraFrameSize(int width, int height, std::size_t& outBytes) noexcept {
    outBytes = 0;
    if (width <= 0 || height <= 0 ||
        width > (std::numeric_limits<int>::max)() / 4) {
        return false;
    }
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    if (h > (std::numeric_limits<std::size_t>::max)() / w ||
        w * h > (std::numeric_limits<std::size_t>::max)() / 4) {
        return false;
    }
    const std::size_t bytes = w * h * 4;
    if (bytes > kMaxDecodedFrameBytes) {
        return false;
    }
    outBytes = bytes;
    return true;
}

} // namespace playlink::decode
