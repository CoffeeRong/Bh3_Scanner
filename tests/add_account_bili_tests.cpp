// B 服添加账号会话测试：编排顺序、验证码等待（注入）、取消、熔断、手动导入。
// MockTransport，无网络；极验回环的 GUI 侧由注入 waiter 模拟。
#include "account/model.hpp"
#include "flow/add_account_bili.hpp"
#include "net/http.hpp"

#include <QJsonDocument>
#include <QJsonObject>

#include <atomic>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

#define CHECK(x)                                                                          \
    do {                                                                                  \
        if (!(x)) {                                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

class CapturingTransport final : public scanner::net::Transport {
public:
    scanner::net::Response send(const scanner::net::Request& request) override {
        last = request;
        calls.push_back(last);
        CHECK(!responses.empty());
        const scanner::net::Response response = responses.front();
        responses.erase(responses.begin());
        return response;
    }

    scanner::net::Request last;
    std::vector<scanner::net::Request> calls;
    std::vector<scanner::net::Response> responses;
};

constexpr const char* kTestPem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQDDvekdPMHN3AYhm/vktJT+YJr7\n"
    "cI5DcsNKqdsx5DZX0gDuWFuIjzdwButrIYPNmRJ1G8ybDIF7oDW2eEpm5sMbL9zs\n"
    "9ExXCdvqrn51qELbqj0XxtMTIpaCHFSI50PfPpTFV9Xt/hmyVwokoOXFlAEgCn+Q\n"
    "CgGs52bFoYMtyi+xEQIDAQAB\n"
    "-----END PUBLIC KEY-----\n";

scanner::net::Response jsonBody(const QJsonObject& body) {
    scanner::net::Response response;
    response.status = 200;
    response.body = QJsonDocument(body).toJson(QJsonDocument::Compact).toStdString();
    return response;
}

QJsonObject jsonOf(const char* json) {
    return QJsonDocument::fromJson(QByteArray(json)).object();
}

void pushRsa(std::vector<scanner::net::Response>& responses) {
    responses.push_back(jsonBody(QJsonObject{
        {"code", 0},
        {"rsa_key", QString::fromUtf8(kTestPem)},
        {"hash", "hash-1"},
    }));
}
} // namespace


int main() {
    // 1. 成功路径（登录一次即凭据）：verify 验活 → 昵称 → Account 组装。
    {
        CapturingTransport transport;
        std::atomic_bool cancel{false};
        scanner::bilibili::Client client(transport);
        scanner::flow::AddBiliSession session(client, cancel);
        pushRsa(transport.responses);
        transport.responses.push_back(
            jsonBody(jsonOf(R"({"code":0,"uid":437470182,"access_key":"ak-1"})")));
        transport.responses.push_back(
            jsonBody(jsonOf(R"({"retcode":0,"data":{"open_id":"o1","combo_id":"c1","combo_token":"tok-1"}})")));
        transport.responses.push_back(jsonBody(jsonOf(R"({"code":0,"uname":"昵称A"})")));

        std::vector<scanner::flow::AddBiliEvent> events;
        std::string error;
        const auto account = session.run(
            "acct-1", "pw-1",
            [](const scanner::bilibili::CaptchaSeed&) {
                CHECK(false && "无验证码路径不应等待");
                return std::optional<scanner::bilibili::CaptchaAnswer>{};
            },
            [&](const scanner::flow::AddBiliEvent& event) { events.push_back(event); }, error);
        CHECK(account.has_value());
        CHECK(account->uid == "437470182");
        CHECK(account->accessKey == "ak-1");
        CHECK(account->nickname == "昵称A");
        CHECK(account->channel == scanner::account::Channel::Bilibili);
        CHECK(account->verifiedAt > 0);
        CHECK(session.loginFailures() == 0);
        CHECK(events.size() >= 2 && events.front().kind == scanner::flow::AddBiliEvent::Kind::Login);
    }

    // 2. 验证码路径：登录 → CaptchaRequired → waiter 给答案 → 二次登录 → 完成。
    {
        CapturingTransport transport;
        std::atomic_bool cancel{false};
        scanner::bilibili::Client client(transport);
        scanner::flow::AddBiliSession session(client, cancel);
        pushRsa(transport.responses);
        transport.responses.push_back(jsonBody(jsonOf(R"({"code":1001,"message":"需要验证"})")));
        transport.responses.push_back(jsonBody(jsonOf(
            R"({"code":0,"gt":"gt-1","challenge":"ch-1","gt_user_id":"u-1"})")));
        pushRsa(transport.responses); // 二次登录会再次取 RSA 种子（每次 login 现场换取）
        transport.responses.push_back(
            jsonBody(jsonOf(R"({"code":0,"uid":437470182,"access_key":"ak-1"})")));
        transport.responses.push_back(
            jsonBody(jsonOf(R"({"retcode":0,"data":{"open_id":"o1","combo_id":"c1","combo_token":"tok-1"}})")));
        transport.responses.push_back(jsonBody(jsonOf(R"({"code":0,"uname":"昵称A"})")));

        std::string gotGt;
        const auto answerWaiter = [&](const scanner::bilibili::CaptchaSeed& seed) {
            gotGt = seed.gt;
            return scanner::bilibili::CaptchaAnswer{seed.challenge, seed.gtUserId, "val-1"};
        };
        std::string error;
        const auto account = session.run("acct-1", "pw-1", answerWaiter, {}, error);
        CHECK(account.has_value());
        CHECK(account->accessKey == "ak-1");
        CHECK(gotGt == "gt-1");
        CHECK(transport.calls.size() == 7); // rsa + login + start_captcha + rsa + login + verify + userinfo
    }

    // 3. 验证码放弃（waiter 空返回）→ 失败计数 +1。
    {
        CapturingTransport transport;
        std::atomic_bool cancel{false};
        scanner::bilibili::Client client(transport);
        scanner::flow::AddBiliSession session(client, cancel);
        pushRsa(transport.responses);
        transport.responses.push_back(jsonBody(jsonOf(R"({"code":1001})")));
        transport.responses.push_back(jsonBody(jsonOf(
            R"({"code":0,"gt":"gt-1","challenge":"ch-1","gt_user_id":"u-1"})")));

        std::string error;
        const auto account = session.run("acct-1", "pw-1", {}, {}, error);
        CHECK(!account.has_value());
        CHECK(error == "安全验证未完成");
        CHECK(session.loginFailures() == 1);
    }

    // 4. 启动前已取消 → 不发任何请求。
    {
        CapturingTransport transport;
        std::atomic_bool cancel{true};
        scanner::bilibili::Client client(transport);
        scanner::flow::AddBiliSession session(client, cancel);
        std::string error;
        const auto account = session.run("acct-1", "pw-1", {}, {}, error);
        CHECK(!account.has_value());
        CHECK(error == "已取消");
        CHECK(transport.calls.empty());
    }

    // 5. 熔断：连续 5 次失败后直接拒绝，不再发请求。
    {
        CapturingTransport transport;
        std::atomic_bool cancel{false};
        scanner::bilibili::Client client(transport);
        scanner::flow::AddBiliSession session(client, cancel);
        for (int i = 0; i < 5; ++i) {
            pushRsa(transport.responses);
            transport.responses.push_back(
                jsonBody(jsonOf(R"({"code":0,"uid":437470182,"access_key":"ak-1"})")));
            // verify 失败（凭据被服务器拒绝）→ 计入熔断。
            transport.responses.push_back(jsonBody(jsonOf(R"({"retcode":-1,"message":"x"})")));
            std::string error;
            const auto account = session.run("acct-1", "pw-1", {}, {}, error);
            CHECK(!account.has_value());
        }
        CHECK(session.loginFailures() == 5);
        const std::size_t callsBefore = transport.calls.size();
        std::string error;
        const auto account = session.run("acct-1", "pw-1", {}, {}, error);
        CHECK(!account.has_value());
        CHECK(error.find("连续失败") != std::string::npos);
        CHECK(transport.calls.size() == callsBefore); // 熔断期间零请求
    }

    // 6. 手动导入（D-1 后备）：verify 验活 → 昵称 → Account。
    {
        CapturingTransport transport;
        std::atomic_bool cancel{false};
        scanner::bilibili::Client client(transport);
        scanner::flow::AddBiliSession session(client, cancel);
        transport.responses.push_back(
            jsonBody(jsonOf(R"({"retcode":0,"data":{"open_id":"o1","combo_id":"c1","combo_token":"tok-1"}})")));
        transport.responses.push_back(jsonBody(jsonOf(R"({"code":0,"uname":"手动昵称"})")));

        std::string error;
        const auto account = session.importManual("437470182", "ak-manual", {}, error);
        CHECK(account.has_value());
        CHECK(account->uid == "437470182");
        CHECK(account->accessKey == "ak-manual");
        CHECK(account->nickname == "手动昵称");
        CHECK(account->channel == scanner::account::Channel::Bilibili);
    }

    // 7. 手动导入凭据无效 → 计入熔断。
    {
        CapturingTransport transport;
        std::atomic_bool cancel{false};
        scanner::bilibili::Client client(transport);
        scanner::flow::AddBiliSession session(client, cancel);
        transport.responses.push_back(jsonBody(jsonOf(R"({"retcode":-1,"message":"凭据无效"})")));
        std::string error;
        const auto account = session.importManual("437470182", "ak-bad", {}, error);
        CHECK(!account.has_value());
        CHECK(session.loginFailures() == 1);
        CHECK(error.find("凭据无效") != std::string::npos);
    }

    // 8. 入参校验：空账号 / 非法 access_key。
    {
        CapturingTransport transport;
        std::atomic_bool cancel{false};
        scanner::bilibili::Client client(transport);
        scanner::flow::AddBiliSession session(client, cancel);
        std::string error;
        CHECK(!session.run("", "pw-1", {}, {}, error).has_value());
        CHECK(error == "请输入 B 站账号和密码");
        CHECK(!session.importManual("12x", "ak", {}, error).has_value());
        CHECK(error.find("uid") != std::string::npos);
    }

    std::cout << "add_account_bili_tests passed\n";
    return 0;
}

