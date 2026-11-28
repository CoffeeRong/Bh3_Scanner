#include "flow/add_account_bili.hpp"

#include "util/random.hpp"
#include "util/secret.hpp"
#include "util/text.hpp"

namespace scanner::flow {
namespace {
constexpr int kMaxLoginFailures = 5;

void notifyIf(const std::function<void(const AddBiliEvent&)>& notify, AddBiliEvent event) {
    if (notify) notify(event);
}
} // namespace

AddBiliSession::AddBiliSession(bilibili::Client& client, std::atomic_bool& cancel)
    : client_(client), cancel_(cancel) {}

std::optional<account::Account> AddBiliSession::run(
    std::string_view account, std::string_view password, const CaptchaWaiter& waiter,
    const std::function<void(const AddBiliEvent&)>& notify, std::string& error) {
    if (circuitOpen()) {
        error = "连续失败次数过多，请稍后再试";
        return std::nullopt;
    }
    if (account.empty() || password.empty()) {
        error = "请输入 B 站账号和密码";
        return std::nullopt;
    }
    if (cancel_.load()) {
        error = "已取消";
        return std::nullopt;
    }

    auto outcome = [&]() {
        notifyIf(notify, AddBiliEvent{AddBiliEvent::Kind::Login, "正在登录 B 站…"});
        return client_.login(account, password);
    }();
    if (outcome.ok() && outcome.value.kind == bilibili::LoginOutcome::Kind::CaptchaRequired) {
        // 极验回环：种子交给 GUI（启动 CaptchaServer + 浏览器），会话阻塞等待答案。
        notifyIf(notify, AddBiliEvent{AddBiliEvent::Kind::Captcha, "需要在浏览器完成安全验证…"});
        if (cancel_.load()) {
            error = "已取消";
            return std::nullopt;
        }
        const bilibili::CaptchaSeed seed{outcome.value.gt, outcome.value.challenge,
                                         outcome.value.gtUserId};
        const auto answer = waiter ? waiter(seed) : std::nullopt;
        if (cancel_.load()) {
            error = "已取消";
            return std::nullopt;
        }
        if (!answer) {
            ++loginFailures_;
            error = "安全验证未完成";
            return std::nullopt;
        }
        notifyIf(notify, AddBiliEvent{AddBiliEvent::Kind::Login, "正在登录 B 站…"});
        outcome = client_.login(account, password, *answer);
        if (outcome.ok() && outcome.value.kind != bilibili::LoginOutcome::Kind::Credentials) {
            ++loginFailures_; // 带验证码仍失败：不再循环（D-1），交回用户
            error = outcome.value.message.empty() ? "登录失败" : outcome.value.message;
            return std::nullopt;
        }
    }
    if (!outcome.ok()) {
        ++loginFailures_;
        error = outcome.error.message.empty() ? "B 站登录失败" : outcome.error.message;
        return std::nullopt;
    }
    if (outcome.value.kind != bilibili::LoginOutcome::Kind::Credentials) {
        ++loginFailures_;
        error = outcome.value.message.empty() ? "登录失败" : outcome.value.message;
        return std::nullopt;
    }

    // E1 verify：验活。access_key 被吊销在这里暴露（错误映射见设计 §7）。
    notifyIf(notify, AddBiliEvent{AddBiliEvent::Kind::Verify, "正在验证账号凭据…"});
    auto session = client_.verify(outcome.value.uid, outcome.value.accessKey);
    if (!session.ok()) {
        ++loginFailures_;
        error = session.error.message.empty() ? "B 服账号凭据验证失败" : session.error.message;
        return std::nullopt;
    }
    loginFailures_ = 0; // 整个添加流程成功，熔断计数清零
    // combo_token 会话凭据：验活后立即覆写（D-3，不保留）。
    secret::clear(session.value.comboToken);
    return finalize(outcome.value.uid, outcome.value.accessKey, notify, error);
}

std::optional<account::Account> AddBiliSession::importManual(
    std::string_view uid, std::string_view accessKey,
    const std::function<void(const AddBiliEvent&)>& notify, std::string& error) {
    if (circuitOpen()) {
        error = "连续失败次数过多，请稍后再试";
        return std::nullopt;
    }
    if (!text::isDigits(uid) || accessKey.empty() || !text::isPrintableSecret(accessKey) ||
        accessKey.size() > 128) {
        error = "请输入正确的 uid 与 access_key";
        return std::nullopt;
    }
    notifyIf(notify, AddBiliEvent{AddBiliEvent::Kind::Verify, "正在验证账号凭据…"});
    auto session = client_.verify(uid, accessKey);
    if (!session.ok()) {
        ++loginFailures_;
        error = session.error.message.empty() ? "B 服账号凭据验证失败" : session.error.message;
        return std::nullopt;
    }
    loginFailures_ = 0; // 整个导入流程成功，熔断计数清零
    secret::clear(session.value.comboToken);
    return finalize(uid, accessKey, notify, error);
}

std::optional<account::Account> AddBiliSession::finalize(
    std::string_view uid, std::string_view accessKey,
    const std::function<void(const AddBiliEvent&)>& notify, std::string& error) {
    notifyIf(notify, AddBiliEvent{AddBiliEvent::Kind::Verify, "正在获取账号昵称…"});
    account::Account account;
    account.id = random::uuidV4();
    if (account.id.empty()) {
        error = "无法生成账号标识";
        return std::nullopt;
    }
    account.uid = std::string(uid);
    account.accessKey = std::string(accessKey);
    account.channel = account::Channel::Bilibili;
    account.verifiedAt = text::nowSeconds();
    account.createdAt = text::nowSeconds();
    if (auto name = client_.nickname(account.uid, account.accessKey)) {
        account.nickname = std::move(*name);
    }
    return account;
}
} // namespace scanner::flow
