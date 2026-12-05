#pragma once

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

namespace playlink::decode {

// Wait for a scheduled presentation time without making Stop() wait for an
// arbitrarily distant PTS. Polling at a short interval keeps cancellation
// responsive while retaining steady-clock deadline accuracy.
template <typename StopPredicate>
bool WaitUntilPresentationDeadline(
    std::chrono::steady_clock::time_point deadline,
    StopPredicate&& stopRequested) {
    constexpr auto kCancellationPollInterval = std::chrono::milliseconds(10);
    const auto maxSleep =
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            kCancellationPollInterval);
    while (!stopRequested()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return true;
        std::this_thread::sleep_for((std::min)(deadline - now, maxSleep));
    }
    return false;
}

} // namespace playlink::decode
