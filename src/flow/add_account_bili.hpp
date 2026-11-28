#pragma once
#include "account/model.hpp"
#include "bilibili/client.hpp"

#include <atomic>
#include <functional>
#include <optional>
#include <string>

namespace scanner::flow {

struct AddBiliEvent {
    enum class Kind { Login, Captcha, Verify } kind = Kind::Login;
    std::string message;
};

// B 服添加账号会话（设计 §5.1）：B 站账密协议登录 →（需要时极验回环）→
// E1 verify 验活 → E6 昵称 → 组装 Account。阻塞式，工作线程调用；
// notify 在工作线程回调，UI 需经 Async::post 投递。
//
// 安全边界：密码只在内存瞬时存在（client 发送后覆写请求体），combo_token 由
// verify 换取后即刻覆写（D-3）；凭据绝不落盘、不进日志。连续失败 ≥5 次熔断
// （吸取 passport 限流教训，QR_PROBE.md §最终修复），成功后清零。
class AddBiliSession {
public:
    // 等待极验答案：GUI 实现 = CaptchaServer + 浏览器 + resultReady 信号；
    // 测试注入直接给答案。返回空 = 用户放弃或等待超时。
    using CaptchaWaiter =
        std::function<std::optional<bilibili::CaptchaAnswer>(const bilibili::CaptchaSeed& seed)>;

    explicit AddBiliSession(bilibili::Client& client, std::atomic_bool& cancel);

    // 账密登录流程。error 返回中文可行动文案（取消时为"已取消"）。
    std::optional<account::Account> run(
        std::string_view account, std::string_view password, const CaptchaWaiter& waiter,
        const std::function<void(const AddBiliEvent&)>& notify, std::string& error);

    // 手动导入后备路径（D-1）：uid + access_key → verify 验活 → 昵称 → Account。
    std::optional<account::Account> importManual(
        std::string_view uid, std::string_view accessKey,
        const std::function<void(const AddBiliEvent&)>& notify, std::string& error);

    int loginFailures() const { return loginFailures_; }

private:
    static constexpr int kMaxLoginFailures = 5;
    bool circuitOpen() const { return loginFailures_ >= kMaxLoginFailures; }
    std::optional<account::Account> finalize(std::string_view uid, std::string_view accessKey,
                                             const std::function<void(const AddBiliEvent&)>& notify,
                                             std::string& error);

    bilibili::Client& client_;
    std::atomic_bool& cancel_;
    int loginFailures_ = 0;
};

} // namespace scanner::flow
