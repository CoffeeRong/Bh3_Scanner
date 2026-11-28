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
    if (account.channel == account::Channel::Bilibili) {
        return runBilibili(account, qr, cancel);
    }
    return runOfficial(account, qr, cancel);
}

LoginResult GameLogin::runOfficial(const account::Account& account, const QrPayload& qr,
                                   const std::atomic_bool& cancel) const {
    LoginResult result;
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
    const auto scanned = official_.markScanned(qr.game, qr.ticket);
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

    const auto confirmed = official_.confirmLogin(scanned.value, account.stoken, account.mid);
    if (!confirmed.ok()) {
        result = mapApiError(confirmed.error, LoginResult::Code::ConfirmRejected);
        if (result.code == LoginResult::Code::Expired) result.message = "二维码已过期，请重新回到登录界面";
        return result;
    }
    result.code = LoginResult::Code::Success;
    result.message = "登录已确认";
    return result;
}

LoginResult GameLogin::runBilibili(const account::Account& account, const QrPayload& qr,
                                   const std::atomic_bool& cancel) const {
    LoginResult result;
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
    if (!text::isDigits(account.uid, 20) || account.accessKey.empty() ||
        !text::isPrintableSecret(account.accessKey, 128)) {
        result.code = LoginResult::Code::AccountInvalid;
        result.message = "B 服账号凭据不完整，请移除后重新添加该账号";
        return result;
    }
    if (cancel.load()) {
        result.code = LoginResult::Code::Cancelled;
        result.message = "已取消";
        return result;
    }

    // 第 1 步：现场换取 combo 会话（D-3：combo_token 不落盘，每次登录现换）。
    // 凭据被吊销在这里暴露，且必须在标记扫码前完成——否则游戏端会看到
    // 一个"已被扫描但永远不确认"的码。
    auto session = bili_.verify(account.uid, account.accessKey);
    if (!session.ok()) {
        result = mapApiError(session.error, LoginResult::Code::AccountInvalid);
        if (result.code == LoginResult::Code::AccountInvalid && result.message.empty()) {
            result.message = "B 服账号凭据已失效，请移除后重新添加该账号";
        }
        result.message = "凭据校验失败：" + result.message; // 阶段标识，便于定位
        return result;
    }
    const auto clearSession = [&session] { secret::clear(session.value.comboToken); };
    if (cancel.load()) {
        clearSession();
        result.code = LoginResult::Code::Cancelled;
        result.message = "已取消";
        return result;
    }

    // 第 2 步：dispatch（confirm 的 ext 必填）。社区源断档时明确失败，
    // 不伪造成功——这条信息是游戏端选服用的，猜不得。
    const auto dispatch = dispatch_.resolve(text::nowSeconds());
    if (!dispatch.ok()) {
        clearSession();
        result.code = LoginResult::Code::DispatchFailed;
        result.message = dispatch.error.message.empty()
                             ? "无法获取 B 服登录分发信息，请在设置中更新版本号后重试"
                             : "获取分发信息失败：" + dispatch.error.message;
        return result;
    }
    if (cancel.load()) {
        clearSession();
        result.code = LoginResult::Code::Cancelled;
        result.message = "已取消";
        return result;
    }

    // 第 3 步：标记已扫。用 bilibili::Client::scan（不是官服 markScanned）：
    // 端点相同，但 B 服的 device 必须是 combo 常量，否则 confirm 会报 -105
    // （服务器校验"确认的 device == 扫码的 device"）。
    const auto scanned = bili_.scan(qr.ticket);
    if (!scanned.ok()) {
        clearSession();
        result = mapApiError(scanned.error, LoginResult::Code::ScanRejected);
        if (result.code == LoginResult::Code::Expired) {
            result.message = "二维码已过期，请重新回到登录界面";
        } else {
            result.message = "标记扫码失败：" + result.message;
        }
        return result;
    }
    if (cancel.load()) {
        clearSession();
        result.code = LoginResult::Code::Cancelled;
        result.message = "已取消";
        return result;
    }

    // 第 4 步：E3 combo 确认（channel_id=14 + dispatch）。
    // 账号昵称作为 asterisk_name 传给游戏端（否则会显示成固定的"桌面扫码器用户"）。
    const auto confirmed =
        bili_.confirm(qr.ticket, session.value, dispatch.value, account.nickname);
    clearSession(); // 会话凭据只在本次确认内有效
    if (!confirmed.ok()) {
        result = mapApiError(confirmed.error, LoginResult::Code::ConfirmRejected);
        if (result.code == LoginResult::Code::Expired) {
            result.message = "二维码已过期，请重新回到登录界面";
        } else {
            result.message = "确认登录失败：" + result.message;
        }
        return result;
    }
    result.code = LoginResult::Code::Success;
    result.message = "登录已确认（B服）";
    return result;
}
} // namespace scanner::flow
