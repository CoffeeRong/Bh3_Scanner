#pragma once
#include "account/model.hpp"
#include "mihoyo/client.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace scanner::flow {
struct AddAccountEvent {
    enum class Kind { QrReady, Waiting, Scanned, Exchanging };
    Kind kind = Kind::Waiting;
    std::string url; // QrReady only; the caller renders it and must not log it
    std::int64_t expiresAt = 0;
    std::string message;
};

// Drives the "add official account" flow: request a miHoYo login QR, poll until
// the user confirms it in the miHoYo app, then exchange the game token for a
// long-lived stoken. Blocking; call from a worker thread.
class AddAccountSession {
public:
    AddAccountSession(mihoyo::Client& client, std::atomic_bool& cancel, int pollIntervalMs = 1500)
        : client_(client), cancel_(cancel), pollMs_(pollIntervalMs) {}

    std::optional<account::Account> run(
        Game game, const std::function<void(const AddAccountEvent&)>& notify, std::string& error);

private:
    bool sleepInterruptibly(int milliseconds) const;

    mihoyo::Client& client_;
    std::atomic_bool& cancel_;
    int pollMs_;
};
} // namespace scanner::flow
