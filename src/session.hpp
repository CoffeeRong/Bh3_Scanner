#pragma once
#include "scan/ticket_cache.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// Dependency-free control logic only. All public methods must be called on
// one owning thread; workers return their session generation with each event.
//
// AutoConfirmPending exists so "we decided to confirm on the user's behalf" is
// a distinct, cancellable state: the countdown can be aborted (the user clicked
// the notification, the window moved, the account changed) and an aborted
// decision must never turn into a late confirmation request.
namespace scanner {
enum class State { Idle, PreparingAccount, WaitingForGame, Capturing,
                   Recovering, Scanning, ConfirmPending, AutoConfirmPending,
                   Confirming, Success, Failed };
enum class Target { None, Displays, GameWindow };
struct Snapshot {
    State state;
    Target target;
    bool autoDetect;
    bool gameAvailable;
    std::uint64_t generation;
};
class Session {
public:
    std::uint64_t start(bool autoDetect, bool gameAvailable = false) {
        ++generation_; state_ = State::PreparingAccount; target_ = Target::None;
        autoDetect_ = autoDetect; gameAvailable_ = gameAvailable;
        activeTicket_.reset(); seen_.clear(); return generation_;
    }
    void stop() {
        ++generation_; state_ = State::Idle; target_ = Target::None;
        activeTicket_.reset(); seen_.clear();
    }
    Snapshot snapshot() const { return {state_, target_, autoDetect_, gameAvailable_, generation_}; }
    void accountReady(std::uint64_t g, bool ok) {
        if (!valid(g) || state_ != State::PreparingAccount) return;
        if (!ok) { state_ = State::Failed; return; }
        selectTarget();
    }
    void setAutoDetect(bool enabled) {
        autoDetect_ = enabled;
        // A pending network operation is not cancelled by target changes.
        if (state_ != State::WaitingForGame && state_ != State::Capturing && state_ != State::Recovering) return;
        if (!enabled) { target_ = Target::Displays; state_ = State::Capturing; }
        else if (gameAvailable_) { target_ = Target::GameWindow; state_ = State::Capturing; }
        // When enabled in-session without a game, retain display scanning.
    }
    void gameAppeared(std::uint64_t g) {
        if (!valid(g)) return;
        // The capture worker announces changes of HWND or monitor, including
        // replacements without a preceding gameClosed event.
        if (gameAvailable_) invalidateAutoConfirm(g);
        gameAvailable_ = true;
        if (autoDetect_ && (state_ == State::WaitingForGame || state_ == State::Capturing || state_ == State::Recovering)) {
            target_ = Target::GameWindow; state_ = State::Capturing;
        }
    }
    void gameClosed(std::uint64_t g) {
        if (!valid(g)) return;
        gameAvailable_ = false;
        invalidateAutoConfirm(g);
        if (autoDetect_ && target_ == Target::GameWindow &&
            (state_ == State::Capturing || state_ == State::Recovering)) {
            target_ = Target::None; state_ = State::WaitingForGame;
        }
    }
    void captureLost(std::uint64_t g) {
        if (!valid(g)) return;
        invalidateAutoConfirm(g);
        if (state_ == State::Capturing) state_ = State::Recovering;
    }
    void captureRecovered(std::uint64_t g) {
        if (valid(g) && state_ == State::Recovering) state_ = State::Capturing;
    }
    // Call only after validating host, game, expiry and account/channel support.
    // Without an expiry the ticket is deduplicated for the whole session.
    bool submitTicket(std::uint64_t g, std::string ticket) {
        return submitTicket(g, std::move(ticket), TicketCache::kNeverExpires, 0);
    }
    // `expiresAt`/`now` are the QR code's own timestamps: once the code expires a
    // refreshed code (new ticket) is accepted, and the same ticket after expiry
    // is accepted too rather than being blocked by a stale dedupe entry.
    bool submitTicket(std::uint64_t g, std::string ticket, std::int64_t expiresAt,
                      std::int64_t now) {
        if (!valid(g) || state_ != State::Capturing || ticket.empty()) return false;
        if (!seen_.admit(ticket, expiresAt, now)) return false;
        seen_.prune(now);
        activeTicket_ = std::move(ticket);
        state_ = State::Scanning;
        return true;
    }
    // `autoConfirm` asks for the AutoConfirmPending state instead of the user
    // prompt. The caller must have already obtained an Allow decision.
    void scanResult(std::uint64_t g, bool ok, bool autoConfirm = false) {
        if (!valid(g) || state_ != State::Scanning) return;
        if (!ok) { activeTicket_.reset(); selectTarget(); return; }
        state_ = autoConfirm ? State::AutoConfirmPending : State::ConfirmPending;
    }
    // True exactly once, when the caller should commit the automatic decision.
    bool autoConfirmDue(std::uint64_t g) {
        if (!valid(g) || state_ != State::AutoConfirmPending) return false;
        state_ = State::Confirming;
        return true;
    }
    void confirm(std::uint64_t g) {
        if (valid(g) && state_ == State::ConfirmPending) state_ = State::Confirming;
    }
    // The user dismissed the confirmation prompt, or the automatic countdown was
    // aborted: forget this ticket and resume capture. The ticket stays in the
    // dedupe window so the same QR is not offered again immediately.
    bool cancelPending(std::uint64_t g) {
        if (!valid(g) || (state_ != State::ConfirmPending && state_ != State::AutoConfirmPending))
            return false;
        if (state_ == State::AutoConfirmPending && activeTicket_) seen_.suppress(*activeTicket_);
        activeTicket_.reset();
        selectTarget();
        return true;
    }
    // `retireTicket` marks the ticket as spent (confirmed, or known expired) so
    // the same game screen cannot trigger another confirmation later.
    void confirmResult(std::uint64_t g, bool ok, bool retireTicket = false) {
        if (valid(g) && state_ == State::Confirming) {
            if (activeTicket_ && (ok || retireTicket)) seen_.retire(*activeTicket_);
            state_ = ok ? State::Success : State::Failed; activeTicket_.reset();
        }
    }
    // Debug logging only: never persist, never display in full.
    std::optional<std::string> activeTicket() const { return activeTicket_; }
    // Whether the user cancelled this ticket's automatic confirmation.
    bool isSuppressed(const std::string& ticket) const { return seen_.isSuppressed(ticket); }
private:
    bool valid(std::uint64_t g) const { return g == generation_ && state_ != State::Idle; }
    void invalidateAutoConfirm(std::uint64_t g) {
        if (state_ == State::AutoConfirmPending) cancelPending(g);
    }
    void selectTarget() {
        // When following is enabled mid-scan, retain the existing display
        // capture until a game window is found.
        if (!autoDetect_) target_ = Target::Displays;
        else if (gameAvailable_) target_ = Target::GameWindow;
        else if (target_ != Target::Displays) target_ = Target::None;
        state_ = target_ == Target::None ? State::WaitingForGame : State::Capturing;
    }
    State state_ = State::Idle; Target target_ = Target::None;
    bool autoDetect_ = true, gameAvailable_ = false;
    std::uint64_t generation_ = 0;
    std::optional<std::string> activeTicket_;
    TicketCache seen_;
};
}
