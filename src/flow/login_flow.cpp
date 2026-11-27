#include "flow/login_flow.hpp"

#include "util/secret.hpp"
#include "util/text.hpp"

namespace scanner::flow {
LoginResult mapApiError(const mihoyo::ApiError& error, LoginResult::Code fallback) {
    using Kind = mihoyo::ApiError::Kind;
    LoginResult result;
    result.message = error.message;
    switch (error.kind) {
        case Kind::None: result.code = LoginResult::Code::Success; break;
        case Kind::Transport: result.code = LoginResult::Code::Network; break;
        case Kind::Http:
            result.code = LoginResult::Code::Network;
            if (result.message.empty()) result.message = "服务器暂时不可用";
            break;
        case Kind::Expired: result.code = LoginResult::Code::Expired; break;
        case Kind::Unsupported: result.code = LoginResult::Code::UnsupportedChannel; break;
        case Kind::Protocol:
        case Kind::Server:
        default: result.code = fallback; break;
    }
    if (result.message.empty()) result.message = "登录失败";
    return result;
}

LoginResult GameLogin::run(const account::Account& account, const QrPayload& qr,
                           const std::atomic_bool& cancel) const {
    LoginResult result;
    if (account.channel == account::Channel::Bilibili) {
        result.code = LoginResult::Code::UnsupportedChannel;
        result.message = "B服账号暂不支持游戏登录，请使用官服账号";
        return result;
    }
    if (qr.game != Game::Honkai3) {
        result.code = LoginResult::Code::WrongGame;
        result.message = "该二维码不属于崩坏3";
        return result;
    }
    if (qr.expiresAt <= text::nowSeconds()) {
        result.code = LoginResult::Code::Expired;
        result.message = "二维码已过期，请重新回到登录界面";
        return result;
    }
    if (!text::isDigits(account.uid, 20) || !text::isPrintableSecret(account.stoken) ||
        !text::isPrintableSecret(account.mid, 128)) {
        result.code = LoginResult::Code::AccountInvalid;
        result.message = "账号凭据不完整，请重新添加账号";
        return result;
    }
    if (cancel.load()) {
        result.code = LoginResult::Code::Cancelled;
        result.message = "已取消";
        return result;
    }

    // Official-account confirmation (verified against upstream MHY_Scanner and
    // the live API, 2026-11-27): panda scan hands back a passport confirmation
    // URL, and the confirmation itself goes through passport scanQRLogin /
    // confirmQRLogin with the stoken cookie — no game_token exchange.
    const auto scanned = client_.markScanned(qr.game, qr.ticket);
    if (!scanned.ok()) {
        result = mapApiError(scanned.error, LoginResult::Code::ScanRejected);
        if (result.code == LoginResult::Code::Expired) result.message = "二维码已过期，请重新回到登录界面";
        return result;
    }
    if (cancel.load()) {
        result.code = LoginResult::Code::Cancelled;
        result.message = "已取消";
        return result;
    }

    const auto confirmed = client_.confirmLogin(scanned.value, account.stoken, account.mid);
    if (!confirmed.ok()) {
        result = mapApiError(confirmed.error, LoginResult::Code::ConfirmRejected);
        if (result.code == LoginResult::Code::Expired) result.message = "二维码已过期，请重新回到登录界面";
        return result;
    }
    result.code = LoginResult::Code::Success;
    result.message = "登录已确认";
    return result;
}
} // namespace scanner::flow
