#include "decode/PresentationWait.hpp"

#include <chrono>
#include <cstddef>

int main() {
    using Clock = std::chrono::steady_clock;
    using playlink::decode::WaitUntilPresentationDeadline;

    // An already-due frame is presented immediately.
    if (!WaitUntilPresentationDeadline(Clock::now() - std::chrono::milliseconds(1),
                                      [] { return false; })) {
        return 1;
    }

    // A stop request takes priority over a future presentation deadline.
    if (WaitUntilPresentationDeadline(Clock::now() + std::chrono::hours(1),
                                      [] { return true; })) {
        return 2;
    }

    // Cancellation is polled while waiting, rather than sleeping until a
    // potentially distant PTS deadline.
    std::size_t polls = 0;
    const auto started = Clock::now();
    const bool presented = WaitUntilPresentationDeadline(
        started + std::chrono::hours(1), [&polls] { return ++polls >= 3; });
    const auto elapsed = Clock::now() - started;
    if (presented || polls != 3 || elapsed > std::chrono::milliseconds(100)) {
        return 3;
    }
    return 0;
}
