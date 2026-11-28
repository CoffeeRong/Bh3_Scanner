#pragma once
#include "account/model.hpp"
#include "qr_parser.hpp"

#include <cstdint>
#include <string>

// Decides whether a detected, validated QR code may be confirmed without asking
// the user. Pure logic: no I/O, no clock, no Qt. The caller owns the countdown
// and the actual confirmation request.
namespace scanner {

struct AutoConfirmSettings {
    bool enabled = false;
    int delayMs = 5000;       // clamped to [3000, 15000]
    int maxPerSession = 3;    // clamped to [1, 10]
};

// 自动确认面向整个扫码器：渠道不是判定维度（D-2 决策）。官服与 B 服账号走同一策略，
// 渠道错配只能在确认层由服务器拒绝暴露——因此"失败即降级"是这里最重要的护栏。
enum class AutoConfirmDecision {
    Allow,
    Disabled,
    LimitReached,
    Suppressed,
    NotFresh,
    WrongGame,
    Expired,
};

inline const char* decisionLabel(AutoConfirmDecision decision) {
    switch (decision) {
        case AutoConfirmDecision::Allow: return "允许自动确认";
        case AutoConfirmDecision::Disabled: return "自动确认未启用";
        case AutoConfirmDecision::LimitReached: return "已达本次会话自动登录上限";
        case AutoConfirmDecision::Suppressed: return "该二维码已被取消过，需手动确认";
        case AutoConfirmDecision::NotFresh: return "识别结果不是当前帧";
        case AutoConfirmDecision::WrongGame: return "不是崩坏3的登录二维码";
        case AutoConfirmDecision::Expired: return "二维码已过期";
    }
    return "不允许自动确认";
}

class AutoConfirmPolicy {
public:
    static constexpr int kMinDelayMs = 3000;
    static constexpr int kMaxDelayMs = 15000;
    static constexpr int kMinPerSession = 1;
    static constexpr int kMaxPerSession = 10;

    void configure(const AutoConfirmSettings& settings) {
        settings_.enabled = settings.enabled;
        settings_.delayMs = clamp(settings.delayMs, kMinDelayMs, kMaxDelayMs);
        settings_.maxPerSession = clamp(settings.maxPerSession, kMinPerSession, kMaxPerSession);
    }

    const AutoConfirmSettings& settings() const { return settings_; }
    bool enabled() const { return settings_.enabled && !failed_; }
    int delayMs() const { return settings_.delayMs; }
    int used() const { return used_; }
    bool failedThisSession() const { return failed_; }

    // `ticketSuppressed` is the caller's view of TicketCache::isSuppressed: the
    // policy stays free of storage details.
    // 渠道中立（D-2）：官服与 B 服同策略；账号是否可用于该渠道由登录层判定，
    // 错配时服务器拒绝 → 失败即降级（onAutoConfirmFailed）。
    AutoConfirmDecision evaluate(const QrPayload& qr, const account::Account& account,
                                 bool ticketSuppressed, std::int64_t now,
                                 bool fresh = true) const {
        (void)account; // 渠道不再是判定维度，保留参数以免调用方大改
        if (!enabled()) return AutoConfirmDecision::Disabled;
        if (used_ >= settings_.maxPerSession) return AutoConfirmDecision::LimitReached;
        if (ticketSuppressed) return AutoConfirmDecision::Suppressed;
        if (qr.game != Game::Honkai3) return AutoConfirmDecision::WrongGame;
        if (qr.expiresAt <= now) return AutoConfirmDecision::Expired;
        if (!fresh) return AutoConfirmDecision::NotFresh;
        return AutoConfirmDecision::Allow;
    }

    void onAutoConfirmRan() { ++used_; }

    // A single failure disables auto-confirm for the rest of the session so a
    // transient fault cannot be retried in a loop against the server.
    void onAutoConfirmFailed() { failed_ = true; }

    void resetSession() {
        used_ = 0;
        failed_ = false;
    }

private:
    static int clamp(int value, int low, int high) {
        return value < low ? low : (value > high ? high : value);
    }

    AutoConfirmSettings settings_;
    int used_ = 0;
    bool failed_ = false;
};
} // namespace scanner
