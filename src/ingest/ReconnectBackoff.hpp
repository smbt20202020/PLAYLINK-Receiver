#pragma once

#include <algorithm>

namespace playlink::ingest {

// Calculate bounded exponential reconnect backoff without sleeping or touching
// transport state. Keeping this policy pure makes retry behavior deterministic
// and independently testable.
inline int ComputeReconnectDelayMs(int baseDelayMs, int maxDelayMs, int attemptNumber) noexcept {
    const int base = (std::max)(100, baseDelayMs);
    const int cap = (std::max)(base, maxDelayMs);
    if (attemptNumber <= 1) {
        return base;
    }

    int delay = base;
    for (int attempt = 1; attempt < attemptNumber && delay < cap; ++attempt) {
        if (delay > cap / 2) {
            return cap;
        }
        delay *= 2;
    }
    return (std::min)(delay, cap);
}

} // namespace playlink::ingest
