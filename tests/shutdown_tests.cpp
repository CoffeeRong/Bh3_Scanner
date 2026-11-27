#include "scan/shutdown.hpp"

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>

using scanner::ShutdownGuard;
using Phase = ShutdownGuard::Phase;

int main() {
    ShutdownGuard guard;
    assert(guard.phase() == Phase::Running);
    assert(!guard.sealed() && !guard.done());

    assert(guard.begin());
    assert(guard.phase() == Phase::Sealing && guard.sealed());
    // A second close request must not restart the sequence.
    assert(!guard.begin());
    assert(guard.phase() == Phase::Sealing);

    // Racing callers: a stale stage cannot move the sequence backwards.
    assert(guard.advance(Phase::Joining));
    assert(!guard.advance(Phase::Sealing));
    assert(!guard.advance(Phase::Joining));
    assert(guard.phase() == Phase::Joining);

    assert(guard.advance(Phase::Done));
    assert(guard.done());
    assert(!guard.advance(Phase::Done));
    assert(!guard.advance(Phase::Persisting));
    assert(guard.phase() == Phase::Done);

    // Timeouts exist and stay ordered: joining cannot outlast draining.
    assert(ShutdownGuard::kJoinTimeoutMs > 0);
    assert(ShutdownGuard::kDrainTimeoutMs >= ShutdownGuard::kJoinTimeoutMs);

    // Every phase is nameable for the log line written during shutdown.
    const Phase phases[] = {Phase::Running, Phase::Sealing, Phase::Cancelling,
                            Phase::Joining, Phase::Draining, Phase::Persisting,
                            Phase::Done};
    for (auto phase : phases) {
        const char* name = ShutdownGuard::name(phase);
        assert(name != nullptr && std::strlen(name) > 0);
    }
    std::cout << "Shutdown guard tests passed\n";
}
