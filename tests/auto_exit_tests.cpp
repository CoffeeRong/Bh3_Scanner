#include "scan/auto_exit.hpp"

#include <cassert>
#include <iostream>

int main() {
    using scanner::shouldAutoExitAfterLogin;

    // Full truth table: only "enabled + successful + not already shutting down"
    // may schedule the automatic exit.
    for (int mask = 0; mask < 8; ++mask) {
        const bool enabled = (mask & 1) != 0;
        const bool succeeded = (mask & 2) != 0;
        const bool shuttingDown = (mask & 4) != 0;
        const bool expected = enabled && succeeded && !shuttingDown;
        assert(shouldAutoExitAfterLogin(enabled, succeeded, shuttingDown) == expected);
    }

    // Manual and automatic successful logins share the rule; failure stays open.
    assert(shouldAutoExitAfterLogin(true, true, false));
    assert(!shouldAutoExitAfterLogin(true, false, false));
    assert(!shouldAutoExitAfterLogin(false, true, false));
    assert(!shouldAutoExitAfterLogin(true, true, true));

    // The delay is a fixed product decision, not a user-tunable setting.
    static_assert(scanner::kAutoExitDelayMs == 1000);

    std::cout << "Auto-exit tests passed\n";
    return 0;
}
