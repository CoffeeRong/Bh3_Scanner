#include "account/model.hpp"
#include "qr_parser.hpp"
#include "scan/auto_confirm.hpp"
#include "scan/ticket_cache.hpp"

#include <cassert>
#include <cstring>
#include <iostream>

using namespace scanner;

int main() {
    account::Account official;
    official.channel = account::Channel::Official;
    account::Account bilibili;
    bilibili.channel = account::Channel::Bilibili;

    const QrPayload qr{Game::Honkai3, "0123456789abcdef01234567", 1000};
    TicketCache cache;
    AutoConfirmPolicy policy;

    // Off by default: the existing manual flow must be unchanged.
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 100) == AutoConfirmDecision::Disabled);
    assert(!policy.enabled());

    AutoConfirmSettings settings;
    settings.enabled = true;
    policy.configure(settings);
    assert(policy.enabled());
    assert(policy.delayMs() == 5000);

    // 渠道中立（D-2）：B 服账号与官服账号走同一策略，都能自动确认。
    assert(policy.evaluate(qr, bilibili, cache.isSuppressed(qr.ticket), 100) ==
           AutoConfirmDecision::Allow);
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 100) ==
           AutoConfirmDecision::Allow);

    // Settings are clamped instead of trusted.
    AutoConfirmSettings wild;
    wild.enabled = true;
    wild.delayMs = 1;
    wild.maxPerSession = 99;
    policy.configure(wild);
    assert(policy.delayMs() == AutoConfirmPolicy::kMinDelayMs);
    assert(policy.settings().maxPerSession == AutoConfirmPolicy::kMaxPerSession);
    wild.delayMs = 999999;
    wild.maxPerSession = 0;
    policy.configure(wild);
    assert(policy.delayMs() == AutoConfirmPolicy::kMaxDelayMs);
    assert(policy.settings().maxPerSession == AutoConfirmPolicy::kMinPerSession);

    // Per-session budget.
    AutoConfirmSettings two;
    two.enabled = true;
    two.maxPerSession = 2;
    policy.configure(two);
    policy.onAutoConfirmRan();
    policy.onAutoConfirmRan();
    // Changing the delay while scanning changes the next countdown without
    // replenishing the budget of the current session.
    two.delayMs = 15000;
    policy.configure(two);
    assert(policy.delayMs() == 15000);
    assert(policy.used() == 2);
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 100) == AutoConfirmDecision::LimitReached);
    policy.resetSession();
    assert(policy.used() == 0);
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 100) == AutoConfirmDecision::Allow);

    // A ticket the user cancelled is never confirmed automatically afterwards.
    cache.suppress(qr.ticket);
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 100) == AutoConfirmDecision::Suppressed);
    cache.clear();

    // Remaining gates, each reachable on its own.
    const QrPayload genshin{Game::Genshin, "0123456789abcdef01234567", 1000};
    assert(policy.evaluate(genshin, official, cache.isSuppressed(genshin.ticket), 100) ==
           AutoConfirmDecision::WrongGame);
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 1000) == AutoConfirmDecision::Expired);
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 999, false) == AutoConfirmDecision::NotFresh);

    // One failure disables auto-confirm for the session rather than retrying.
    policy.onAutoConfirmFailed();
    two.delayMs = 3000;
    policy.configure(two);
    assert(policy.delayMs() == 3000);
    assert(policy.failedThisSession());
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 100) == AutoConfirmDecision::Disabled);
    policy.resetSession();
    assert(!policy.failedThisSession());
    assert(policy.evaluate(qr, official, cache.isSuppressed(qr.ticket), 100) == AutoConfirmDecision::Allow);

    // Every decision has user-visible wording.
    for (auto decision : {AutoConfirmDecision::Allow, AutoConfirmDecision::Disabled,
                          AutoConfirmDecision::LimitReached, AutoConfirmDecision::Suppressed,
                          AutoConfirmDecision::NotFresh, AutoConfirmDecision::WrongGame,
                          AutoConfirmDecision::Expired}) {
        const char* label = decisionLabel(decision);
        assert(label != nullptr && std::strlen(label) > 0);
    }
    std::cout << "Auto-confirm policy tests passed\n";
}
