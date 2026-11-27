#include "flow/add_account.hpp"

#include "util/random.hpp"
#include "util/secret.hpp"
#include "util/text.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

namespace scanner::flow {
namespace {
void notifyIf(const std::function<void(const AddAccountEvent&)>& notify, AddAccountEvent event) {
    if (notify) notify(event);
}

// Measured against the live server on 2026-11-27: an unscanned login ticket is
// retired server-side after roughly two minutes (passport URL expire=+120s;
// game QR tickets claim days but die at ~110 s). While nobody scans, the
// session must keep re-fetching a fresh QR — otherwise the dialog shows a dead
// code and the phone reports "扫码失败 / 已失效". Forty fetches bound the
// session at roughly an hour of waiting; a burst of consecutive refreshes is
// never normal (tickets live ~2 minutes), so it stops early instead of
// hammering createQRLogin into a rate limit.
constexpr std::int64_t kTicketRealTtlSeconds = 110;
constexpr int kMaxQrFetches = 40;
constexpr int kMaxConsecutiveRefreshes = 5;
} // namespace

bool AddAccountSession::sleepInterruptibly(int milliseconds) const {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (std::chrono::steady_clock::now() < deadline) {
        if (cancel_.load()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return !cancel_.load();
}

std::optional<account::Account> AddAccountSession::run(
    Game game, const std::function<void(const AddAccountEvent&)>& notify, std::string& error) {
    if (game != Game::Honkai3) {
        error = "当前仅支持添加崩坏3账号";
        return std::nullopt;
    }

    // Passport QRLogin: the phone confirms an account-level ticket and the
    // query returns uid/mid/stoken directly. The older game-QR + getTokenByGameToken
    // path is rejected by the server for desktop clients ("请升级应用版本或删除
    // 账号后重新登录"), which is exactly the failure mode reported 2026-11-27.
    int consecutiveRefreshes = 0;
    for (int fetches = 0; fetches < kMaxQrFetches; ++fetches) {
        auto qr = client_.createPassportQr();
        if (!qr.ok()) {
            error = qr.error.message.empty() ? "无法获取登录二维码" : qr.error.message;
            return std::nullopt;
        }
        const std::int64_t fetchedAt = text::nowSeconds();
        const std::int64_t effectiveExpiry = fetchedAt + kTicketRealTtlSeconds;
        notifyIf(notify, AddAccountEvent{AddAccountEvent::Kind::QrReady, qr.value.url,
                                         effectiveExpiry, {}});

        const std::int64_t deadline = effectiveExpiry + 3;
        int consecutiveFailures = 0;
        bool refresh = false;
        while (!refresh) {
            if (cancel_.load()) {
                error = "已取消";
                return std::nullopt;
            }
            if (text::nowSeconds() > deadline) {
                notifyIf(notify, AddAccountEvent{AddAccountEvent::Kind::Waiting, {}, 0,
                                                 "二维码已自动更新，请扫描屏幕上的新码"});
                refresh = true;
                break;
            }
            if (!sleepInterruptibly(pollMs_)) {
                error = "已取消";
                return std::nullopt;
            }
            auto state = client_.queryPassportQr(qr.value.ticket);
            if (!state.ok()) {
                if (state.error.kind == mihoyo::ApiError::Kind::Expired) {
                    // The server retired the ticket early; rotate to a fresh code
                    // instead of failing — the QR on screen is already dead.
                    if (++consecutiveRefreshes >= kMaxConsecutiveRefreshes) {
                        error = "二维码连续失效（服务器持续拒绝），请稍后再试";
                        return std::nullopt;
                    }
                    notifyIf(notify, AddAccountEvent{AddAccountEvent::Kind::Waiting, {}, 0,
                                                     "二维码已自动更新，请扫描屏幕上的新码"});
                    refresh = true;
                    break;
                }
                if (++consecutiveFailures >= 3) {
                    error = state.error.message.empty() ? "网络连接失败" : state.error.message;
                    return std::nullopt;
                }
                notifyIf(notify, AddAccountEvent{AddAccountEvent::Kind::Waiting, {}, 0, "网络不稳定，正在重试…"});
                continue;
            }
            consecutiveFailures = 0;
            switch (state.value.stat) {
                case mihoyo::QrStat::Init:
                    notifyIf(notify,
                             AddAccountEvent{AddAccountEvent::Kind::Waiting, {}, 0, "请使用米游社 App 扫描二维码"});
                    break;
                case mihoyo::QrStat::Scanned:
                    notifyIf(notify,
                             AddAccountEvent{AddAccountEvent::Kind::Scanned, {}, 0, "已扫码，请在手机上确认登录"});
                    break;
                case mihoyo::QrStat::Confirmed: {
                    notifyIf(notify,
                             AddAccountEvent{AddAccountEvent::Kind::Exchanging, {}, 0, "正在保存账号凭据…"});
                    account::Account account;
                    account.id = random::uuidV4();
                    if (account.id.empty()) {
                        secret::clear(state.value.stoken);
                        error = "无法生成账号标识";
                        return std::nullopt;
                    }
                    account.uid = std::move(state.value.uid);
                    account.mid = std::move(state.value.mid);
                    account.stoken = std::move(state.value.stoken);
                    account.channel = account::Channel::Official;
                    account.createdAt = text::nowSeconds();
                    if (auto name = client_.nickname(account.uid)) account.nickname = *name;
                    return account;
                }
                case mihoyo::QrStat::Expired:
                    if (++consecutiveRefreshes >= kMaxConsecutiveRefreshes) {
                        error = "二维码连续失效（服务器持续拒绝），请稍后再试";
                        return std::nullopt;
                    }
                    refresh = true;
                    break;
                case mihoyo::QrStat::Unknown:
                    break;
            }
        }
        // Rotating: loop around and fetch a fresh QR; QrReady re-renders the dialog.
    }
    error = "长时间未完成扫码，请重新点击「添加官服账号」";
    return std::nullopt;
}
} // namespace scanner::flow
