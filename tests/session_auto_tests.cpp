#include "session.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>

using namespace scanner;

namespace {
std::uint64_t captureSession(Session& session) {
    const auto g = session.start(false); // displays, no game window needed
    session.accountReady(g, true);
    assert(session.snapshot().state == State::Capturing);
    return g;
}

std::uint64_t armGameLogin(Session& session, const char* ticket) {
    const auto g = session.start(true, true);
    session.accountReady(g, true);
    const bool accepted = session.submitTicket(g, ticket, 1000, 100);
    assert(accepted);
    session.scanResult(g, true, true);
    assert(session.snapshot().state == State::AutoConfirmPending);
    return g;
}

void checkCaptureTransitions() {
    Session session;
    auto g = armGameLogin(session, "window-closed");
    session.gameClosed(g);
    assert(session.snapshot().state == State::WaitingForGame);
    assert(session.snapshot().target == Target::None);
    session.gameAppeared(g);
    assert(session.snapshot().state == State::Capturing);
    assert(!session.activeTicket() && !session.autoConfirmDue(g));
    assert(session.isSuppressed("window-closed"));

    g = armGameLogin(session, "capture-lost");
    session.captureLost(g);
    assert(session.snapshot().state == State::Recovering);
    session.captureRecovered(g);
    assert(session.snapshot().state == State::Capturing);
    assert(!session.activeTicket() && !session.autoConfirmDue(g));
    assert(session.isSuppressed("capture-lost"));

    // A replacement window or monitor produces one new GameWindow event.
    g = armGameLogin(session, "window-changed");
    session.gameAppeared(g);
    assert(session.snapshot().state == State::Capturing);
    assert(!session.activeTicket() && !session.autoConfirmDue(g));
    assert(session.isSuppressed("window-changed"));

    // A queued event from the old capture worker must not affect its successor.
    const auto stale = g;
    session.stop();
    g = armGameLogin(session, "new-window");
    session.gameClosed(stale);
    session.gameAppeared(stale);
    session.captureLost(stale);
    assert(session.snapshot().gameAvailable);
    assert(session.snapshot().state == State::AutoConfirmPending);
    assert(!session.autoConfirmDue(stale));
    assert(session.autoConfirmDue(g));
    // Once the login starts, capture loss cannot abort the network operation.
    session.gameClosed(g);
    session.captureLost(g);
    assert(session.snapshot().state == State::Confirming);
}
} // namespace

int main() {
    checkCaptureTransitions();
    Session session;

    // Automatic path: the decision waits in a cancellable state.
    auto g = captureSession(session);
    assert(session.submitTicket(g, "tk-auto", 1000, 100));
    session.scanResult(g, true, true);
    assert(session.snapshot().state == State::AutoConfirmPending);

    // Aborting the countdown returns to capture and never fires a late confirm.
    assert(session.cancelPending(g));
    assert(session.snapshot().state == State::Capturing);
    assert(!session.autoConfirmDue(g));
    assert(!session.activeTicket().has_value());
    // The ticket stays in the dedupe window: the same QR is not offered again.
    assert(!session.submitTicket(g, "tk-auto", 1000, 200));

    // A due decision fires exactly once and then behaves like a manual confirm.
    assert(session.submitTicket(g, "tk-2", 2000, 200));
    session.scanResult(g, true, true);
    assert(session.autoConfirmDue(g));
    assert(session.snapshot().state == State::Confirming);
    assert(!session.autoConfirmDue(g));
    session.confirmResult(g, true);
    assert(session.snapshot().state == State::Success);

    // Manual path is untouched: the prompt state, not the automatic one.
    g = captureSession(session);
    assert(session.submitTicket(g, "tk-3", 3000, 200));
    session.scanResult(g, true, false);
    assert(session.snapshot().state == State::ConfirmPending);
    assert(!session.autoConfirmDue(g));
    assert(session.cancelPending(g));
    assert(session.snapshot().state == State::Capturing);

    // Expiry semantics: still-valid tickets stay suppressed, expired refresh in.
    g = captureSession(session);
    assert(session.submitTicket(g, "tk-4", 1000, 100));
    session.scanResult(g, false);
    assert(session.snapshot().state == State::Capturing);
    assert(!session.submitTicket(g, "tk-4", 1000, 100));
    assert(session.submitTicket(g, "tk-4", 1000, 1001));

    // A confirmed ticket is retired: the game screen may keep showing the old
    // code, and it must never trigger another confirmation, even long after the
    // dedupe window would have released it.
    g = captureSession(session);
    assert(session.submitTicket(g, "tk-6", 5000, 400));
    session.scanResult(g, true, false);
    session.confirm(g);
    session.confirmResult(g, true);
    assert(session.snapshot().state == State::Success);
    assert(!session.submitTicket(g, "tk-6", 5000, 500));
    assert(!session.submitTicket(g, "tk-6", 5000, 50000));

    // A confirmation that failed because the ticket expired is retired too: the
    // same dead code must not prompt the user again and again.
    g = captureSession(session);
    assert(session.submitTicket(g, "tk-7", 6000, 500));
    session.scanResult(g, true, false);
    session.confirm(g);
    session.confirmResult(g, false, true);
    assert(!session.submitTicket(g, "tk-7", 6000, 600));

    // Results from a previous generation are ignored, including the auto path.
    const auto stale = g;
    g = captureSession(session);
    assert(!session.autoConfirmDue(stale));
    assert(!session.cancelPending(stale));

    // A new session forgets the previous dedupe window.
    session.stop();
    g = captureSession(session);
    assert(session.submitTicket(g, "tk-4", 1000, 100));

    // Non-capture states refuse new tickets.
    session.captureLost(g);
    assert(!session.submitTicket(g, "tk-5", 4000, 400));

    std::cout << "Session auto-confirm tests passed\n";
}
