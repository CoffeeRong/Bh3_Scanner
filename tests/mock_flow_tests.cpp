// Offline synthetic flow only. No input, accounts, secrets or network access.
#include "session.hpp"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
using scanner::Session;
using scanner::State;
using scanner::Target;
namespace {
void check(bool value, const char* label) {
    if (!value) throw std::runtime_error(label);
}
void testNormalAndDedup() {
    Session s; const auto g = s.start(false);
    check(s.snapshot().state == State::PreparingAccount, "prepare");
    s.accountReady(g, true); // simulated account-ready signal, no account supplied
    check(s.snapshot().state == State::Capturing && s.snapshot().target == Target::Displays, "capture start");
    // Identifiers are hard-coded dummy strings, not QR payloads or real tickets.
    check(s.submitTicket(g, "dummy-A"), "first simulated scan");
    check(!s.submitTicket(g, "dummy-A"), "no duplicate while scanning");
    s.scanResult(g, false); // simulate rejected scan; no request sent
    check(s.snapshot().state == State::Capturing, "resume after rejection");
    check(!s.submitTicket(g, "dummy-A"), "rejected item not retried");
    check(s.submitTicket(g, "dummy-B"), "new dummy accepted");
    s.scanResult(g, true);
    check(s.snapshot().state == State::ConfirmPending, "waiting for simulated confirmation");
    check(!s.submitTicket(g, "dummy-B"), "no duplicate while waiting");
    s.confirm(g); check(s.snapshot().state == State::Confirming, "confirm begins");
    s.confirmResult(g, true); check(s.snapshot().state == State::Success, "simulated success");
    std::cout << "PASS: dedup, rejected scan, manual confirmation, simulated success\n";
}
void testCancelAndLateCompletion() {
    Session s; auto old = s.start(false); s.accountReady(old, true);
    check(s.submitTicket(old, "dummy-C"), "submit before cancellation");
    s.scanResult(old, true); check(s.snapshot().state == State::ConfirmPending, "pending before stop");
    s.stop(); check(s.snapshot().state == State::Idle, "stop cancels pending");
    s.confirm(old); s.confirmResult(old, true); s.scanResult(old, true);
    check(s.snapshot().state == State::Idle, "late results ignored after stop");
    auto current = s.start(false); s.accountReady(current, true);
    s.scanResult(old, true); s.confirmResult(old, true);
    check(s.snapshot().state == State::Capturing, "old session ignored after restart");
    std::cout << "PASS: stop, stale events ignored, restart isolation\n";
}
void testCaptureRecovery() {
    Session s; auto g = s.start(true); s.accountReady(g, true);
    check(s.snapshot().state == State::WaitingForGame, "waiting for target");
    s.gameAppeared(g); check(s.snapshot().target == Target::GameWindow, "target found");
    s.captureLost(g); check(s.snapshot().state == State::Recovering, "lost");
    check(!s.submitTicket(g, "dummy-D"), "no submission while recovering");
    s.captureRecovered(g); check(s.snapshot().state == State::Capturing, "recovered");
    s.gameClosed(g); check(s.snapshot().state == State::WaitingForGame, "target closed");
    std::cout << "PASS: simulated target and capture recovery\n";
}
}
int main() {
    try { testNormalAndDedup(); testCancelAndLateCompletion(); testCaptureRecovery(); }
    catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return EXIT_FAILURE; }
    std::cout << "All offline mock-flow checks passed. No login was performed.\n";
}
