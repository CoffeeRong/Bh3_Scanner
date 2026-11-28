#pragma once

// Automatic process exit after a successful login. This is a UI lifecycle
// decision, not a state-machine transition: the session has already reached
// Success and the account is persisted. Keeping the predicate pure lets the
// truth table be tested without Qt and keeps MainWindow's wiring small.
//
// Product rule confirmed for v0.5.1: an explicit setting gates the behaviour;
// manual and automatic successful logins share the same rule; a failure never
// closes the program; an in-progress shutdown must not schedule a second exit.
namespace scanner {

inline constexpr int kAutoExitDelayMs = 1000;

inline bool shouldAutoExitAfterLogin(bool enabled, bool loginSucceeded, bool shuttingDown) {
    return enabled && loginSucceeded && !shuttingDown;
}

} // namespace scanner
