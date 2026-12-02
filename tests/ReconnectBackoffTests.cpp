#include "ingest/ReconnectBackoff.hpp"

#include <array>
#include <iostream>

namespace {

bool Expect(const char* name, int actual, int expected) {
    if (actual == expected) {
        return true;
    }
    std::cerr << name << ": expected " << expected << ", got " << actual << '\n';
    return false;
}

} // namespace

int main() {
    using playlink::ingest::ComputeReconnectDelayMs;
    bool passed = true;

    constexpr std::array<int, 7> expected{100, 200, 400, 800, 1600, 3200, 5000};
    for (int attempt = 1; attempt <= static_cast<int>(expected.size()); ++attempt) {
        passed = Expect("exponential backoff", ComputeReconnectDelayMs(50, 5000, attempt),
                        expected[static_cast<std::size_t>(attempt - 1)]) && passed;
    }

    passed = Expect("attempt zero uses base", ComputeReconnectDelayMs(250, 2000, 0), 250) && passed;
    passed = Expect("negative attempt uses base", ComputeReconnectDelayMs(250, 2000, -4), 250) && passed;
    passed = Expect("minimum base delay", ComputeReconnectDelayMs(1, 900, 1), 100) && passed;
    passed = Expect("cap below base", ComputeReconnectDelayMs(700, 100, 8), 700) && passed;
    passed = Expect("large attempt remains capped", ComputeReconnectDelayMs(1000, 10000, 1000000), 10000) && passed;
    passed = Expect("large cap avoids integer overflow",
                    ComputeReconnectDelayMs(1000000000, 2000000000, 4), 2000000000) && passed;

    if (!passed) {
        return 1;
    }
    std::cout << "Reconnect backoff tests passed.\n";
    return 0;
}
