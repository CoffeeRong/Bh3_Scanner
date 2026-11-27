#pragma once
#include <cstdint>

// Shutdown is a sequence, not a flag: each stage exists because the stage before
// it can still call back into the UI. The guard only tracks progress; the
// executor (MainWindow::closeEvent) performs the actual work.
namespace scanner {

class ShutdownGuard {
public:
    enum class Phase {
        Running,     // normal operation
        Sealing,     // refuse new work: buttons disabled, no new sessions
        Cancelling,  // set cancel flags so in-flight requests give up early
        Joining,     // stop the capture thread and wait for it
        Draining,    // run queued callbacks still sitting in the event queue
        Persisting,  // save settings/accounts and geometry
        Done,
    };

    // A capture thread that does not stop within this budget is abandoned rather
    // than blocking exit: a hung DXGI call must not make the app unclosable.
    static constexpr int kJoinTimeoutMs = 3000;
    // Grace period for posted callbacks before the queued connection is dropped.
    static constexpr int kDrainTimeoutMs = 5000;

    static const char* name(Phase phase) {
        switch (phase) {
            case Phase::Running: return "running";
            case Phase::Sealing: return "sealing";
            case Phase::Cancelling: return "cancelling";
            case Phase::Joining: return "joining";
            case Phase::Draining: return "draining";
            case Phase::Persisting: return "persisting";
            case Phase::Done: return "done";
        }
        return "unknown";
    }

    // Idempotent: a second close request while shutdown is running must not
    // restart the sequence.
    bool begin() {
        if (phase_ != Phase::Running) return false;
        phase_ = Phase::Sealing;
        return true;
    }

    // Monotonic: UI code and the window procedure race to advance the same
    // sequence, so a stale caller can never move it backwards.
    bool advance(Phase next) {
        if (next <= phase_ || phase_ == Phase::Done) return false;
        phase_ = next;
        return true;
    }

    Phase phase() const { return phase_; }
    bool sealed() const { return phase_ != Phase::Running; }
    bool done() const { return phase_ == Phase::Done; }

private:
    Phase phase_ = Phase::Running;
};
} // namespace scanner
