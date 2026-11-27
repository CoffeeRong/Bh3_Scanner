#pragma once
#include "net/http.hpp"
#include "qr_parser.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace scanner::mihoyo {
struct GameInfo {
    int appId;
    const char* bizKey;
    const char* displayName;
};
const GameInfo& gameInfo(Game game);
const char* channelName(); // "官服"

struct ApiError {
    enum class Kind { None, Transport, Http, Protocol, Server, Expired, Unsupported };
    Kind kind = Kind::None;
    int retcode = 0;
    std::string message;
    bool ok() const { return kind == Kind::None; }
};

template <typename T>
struct Result {
    T value{};
    ApiError error;
    bool ok() const { return error.ok(); }
    static Result success(T v) { return Result{std::move(v), {}}; }
    static Result failure(ApiError e) { return Result{{}, std::move(e)}; }
};

struct Status {
    ApiError error;
    bool ok() const { return error.ok(); }
};

struct LoginQr {
    std::string url;
    std::string ticket;
    std::int64_t expiresAt = 0;
};

enum class QrStat { Init, Scanned, Confirmed, Expired, Unknown };

struct QrState {
    QrStat stat = QrStat::Unknown;
    std::string uid;       // only for Confirmed; sensitive
    std::string gameToken; // only for Confirmed; sensitive
};

// The passport QRLogin flow ("米游社扫码登录") creates an account-level ticket
// whose confirmation returns the stoken directly. Unlike the game QR flow it
// needs no game_token exchange, which the server now rejects for desktop
// clients ("请升级应用版本或删除账号后重新登录").
struct PassportQr {
    std::string url;
    std::string ticket;
};

struct PassportState {
    QrStat stat = QrStat::Unknown;
    std::string uid;
    std::string mid;
    std::string stoken; // sensitive; only for Confirmed
};

struct Stoken {
    std::string mid;
    std::string stoken; // sensitive
};

// Thin, fail-closed wrapper around the miHoYo account endpoints used by
// MHY_Scanner. It never logs URLs, tickets or tokens and returns structured
// errors instead of throwing.
class Client {
public:
    Client(net::Transport& transport, std::string deviceId);

    Result<LoginQr> createLoginQr(Game game);
    Result<QrState> queryLoginQr(Game game, std::string_view ticket);
    Result<PassportQr> createPassportQr();
    Result<PassportState> queryPassportQr(std::string_view ticket);
    Result<Stoken> exchangeGameToken(std::string_view uid, std::string_view gameToken);
    Result<std::string> gameToken(std::string_view stoken, std::string_view mid);
    // Marks the game QR as scanned and returns the passport confirmation URL the
    // server hands back ("login-platform/mobile.html?...tk=...") — the official
    // flow then confirms through the passport endpoints, not qrcode/confirm
    // (upstream MHY_Scanner v1.16.1; verified against the live API 2026-11-27).
    Result<std::string> markScanned(Game game, std::string_view ticket);
    // Confirms a scanned game QR with the account's stoken: passport scanQRLogin
    // then confirmQRLogin, both authenticated by the stoken cookie. No game
    // token exchange is involved.
    Status confirmLogin(std::string_view passportQrUrl, std::string_view stoken,
                        std::string_view mid);
    std::optional<std::string> nickname(std::string_view uid);

    const std::string& deviceId() const { return deviceId_; }

private:
    net::Request build(std::string url, bool post, std::string body) const;
    net::Request passportRequest(std::string url, std::string body) const;

    net::Transport& transport_;
    std::string deviceId_;
};
} // namespace scanner::mihoyo
