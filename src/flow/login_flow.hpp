#pragma once
#include "account/model.hpp"
#include "mihoyo/client.hpp"
#include "qr_parser.hpp"

#include <atomic>
#include <string>

namespace scanner::flow {
struct LoginResult {
    enum class Code {
        Success,
        UnsupportedChannel,
        WrongGame,
        Expired,
        AccountInvalid,
        ScanRejected,
        ConfirmRejected,
        Network,
        Cancelled
    };
    Code code = Code::Network;
    std::string message;
    bool ok() const { return code == Code::Success; }
};

// Performs the "another device already scanned it" game login: mark the ticket
// as scanned, exchange the stored stoken for a fresh game token, then confirm.
// Blocking; call from a worker thread. Never writes credentials to a log.
class GameLogin {
public:
    explicit GameLogin(mihoyo::Client& client) : client_(client) {}

    LoginResult run(const account::Account& account, const QrPayload& qr,
                    const std::atomic_bool& cancel) const;

private:
    mihoyo::Client& client_;
};

LoginResult mapApiError(const mihoyo::ApiError& error, LoginResult::Code fallback);
} // namespace scanner::flow
