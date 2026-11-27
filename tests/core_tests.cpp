#include "session.hpp"
#include "backoff.hpp"
#include <cassert>
#include <iostream>
using namespace scanner;
int main() {
    Backoff b;
    for (int expected : {100, 250, 500, 1000, 2000, 2000}) assert(b.next().count() == expected);
    b.reset(); assert(b.next().count() == 100);
    Session s;
    auto g = s.start(true);
    s.accountReady(g, true); assert(s.snapshot().state == State::WaitingForGame);
    s.gameAppeared(g); assert(s.snapshot().target == Target::GameWindow);
    s.captureLost(g); assert(s.snapshot().state == State::Recovering);
    s.captureRecovered(g); assert(s.snapshot().state == State::Capturing);
    assert(s.submitTicket(g, "sample")); assert(!s.submitTicket(g, "sample"));
    s.scanResult(g, false); assert(s.snapshot().state == State::Capturing);
    assert(!s.submitTicket(g, "sample"));
    assert(s.submitTicket(g, "sample2")); s.scanResult(g, true);
    s.confirm(g); s.confirmResult(g, true); assert(s.snapshot().state == State::Success);
    s.stop(); s.gameAppeared(g); assert(s.snapshot().state == State::Idle);
    g = s.start(false); s.accountReady(g, true); assert(s.snapshot().target == Target::Displays);
    s.setAutoDetect(true); assert(s.snapshot().target == Target::Displays);
    s.gameAppeared(g); assert(s.snapshot().target == Target::GameWindow);
    s.gameClosed(g); assert(s.snapshot().state == State::WaitingForGame);
    s.setAutoDetect(false); assert(s.snapshot().target == Target::Displays);
    assert(s.submitTicket(g, "other")); s.setAutoDetect(true); s.scanResult(g, false);
    assert(s.snapshot().state == State::Capturing && s.snapshot().target == Target::Displays);
    auto old = g; g = s.start(true); s.accountReady(old, true);
    assert(s.snapshot().state == State::PreparingAccount); s.accountReady(g, false);
    assert(s.snapshot().state == State::Failed);
    std::cout << "All core tests passed\n";
}
