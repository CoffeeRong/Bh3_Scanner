#pragma once
#include "account/model.hpp"
#include "bilibili/client.hpp"
#include "bilibili/dispatch.hpp"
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
        Cancelled,
        // B 服专用：拿不到该游戏版本的 dispatch/oa_token（社区源断档、断网且无缓存）。
        DispatchFailed,
    };
    Code code = Code::Network;
    std::string message;
    bool ok() const { return code == Code::Success; }
};

// 游戏扫码登录。按账号渠道分发（设计 §5.2）：
// - 官服：markScanned → passport scanQRLogin/confirmQRLogin（stoken cookie）；
// - B 服：E1 verify 换 combo 会话 → 取 dispatch → markScanned（同一端点）→ E3 confirm。
// 阻塞式，工作线程调用；不写日志、不含凭据输出。
class GameLogin {
public:
    GameLogin(mihoyo::Client& official, bilibili::Client& bili,
              bilibili::DispatchProvider& dispatch)
        : official_(official), bili_(bili), dispatch_(dispatch) {}

    LoginResult run(const account::Account& account, const QrPayload& qr,
                    const std::atomic_bool& cancel) const;

private:
    LoginResult runOfficial(const account::Account& account, const QrPayload& qr,
                            const std::atomic_bool& cancel) const;
    LoginResult runBilibili(const account::Account& account, const QrPayload& qr,
                            const std::atomic_bool& cancel) const;

    mihoyo::Client& official_;
    bilibili::Client& bili_;
    bilibili::DispatchProvider& dispatch_;
};

LoginResult mapApiError(const mihoyo::ApiError& error, LoginResult::Code fallback);
} // namespace scanner::flow
