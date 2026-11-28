// B 服游戏登录链路测试（设计 §5.2）：verify → dispatch → scan → confirm 的
// 顺序与依赖、confirm payload 的渠道字段、各阶段失败的错误码映射。
// MockTransport，无网络；dispatch 用手动指定避免触网。
#include "account/model.hpp"
#include "bilibili/client.hpp"
#include "bilibili/dispatch.hpp"
#include "flow/login_flow.hpp"
#include "mihoyo/client.hpp"
#include "net/http.hpp"
#include "qr_parser.hpp"
#include "util/text.hpp"

#include <QJsonDocument>
#include <QJsonObject>

#include <atomic>
#include <cstdio>
#include <deque>
#include <iostream>
#include <string>
#include <vector>

namespace {

#define CHECK(x)                                                                          \
    do {                                                                                  \
        if (!(x)) {                                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
            std::fflush(stderr);                                                          \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

class ScriptedTransport final : public scanner::net::Transport {
public:
    scanner::net::Response send(const scanner::net::Request& request) override {
        requests.push_back(request);
        if (script.empty()) {
            scanner::net::Response empty;
            empty.error = "no scripted response";
            return empty;
        }
        const scanner::net::Response response = script.front();
        script.pop_front();
        return response;
    }

    std::vector<scanner::net::Request> requests;

private:
    std::deque<scanner::net::Response> script;

public:
    void push(scanner::net::Response response) { script.push_back(std::move(response)); }
};

scanner::net::Response jsonResponse(const QJsonObject& body) {
    scanner::net::Response response;
    response.status = 200;
    response.body = QJsonDocument(body).toJson(QJsonDocument::Compact).toStdString();
    return response;
}

QJsonObject envelope(int retcode, const QJsonObject& data) {
    return QJsonObject{{"retcode", retcode}, {"message", QString()}, {"data", data}};
}

QJsonObject envelope(int retcode, const char* message) {
    return QJsonObject{{"retcode", retcode}, {"message", QString::fromUtf8(message)},
                       {"data", QJsonObject{}}};
}

scanner::net::Response verifyOk() {
    return jsonResponse(envelope(0, QJsonObject{{"open_id", "open-1"},
                                                {"combo_id", "combo-1"},
                                                {"combo_token", "token-1"}}));
}
scanner::net::Response scanOk() {
    // B 服不看 passport_qr_url，只要 retcode=0。
    return jsonResponse(envelope(0, QJsonObject{}));
}
scanner::net::Response confirmOk() { return jsonResponse(envelope(0, QJsonObject{})); }

scanner::account::Account biliAccount() {
    scanner::account::Account account;
    account.id = "99999999-8888-7777-6666-555555555555";
    account.uid = "437470182";
    account.channel = scanner::account::Channel::Bilibili;
    account.accessKey = "ak-1";
    account.nickname = "B服账号";
    return account;
}

scanner::QrPayload qrPayload() {
    scanner::QrPayload qr;
    qr.game = scanner::Game::Honkai3;
    qr.ticket = "0123456789abcdef01234567";
    qr.expiresAt = scanner::text::nowSeconds() + 300;
    return qr;
}

// 手动 dispatch 的夹具：三件套 + 登录器。
struct Fixture {
    explicit Fixture(scanner::net::Transport& transport)
        : official(transport, "device-1"), bili(transport) {}

    scanner::mihoyo::Client official;
    scanner::bilibili::Client bili;
    // 手动 dispatch：不触网、不依赖测试机上的缓存文件。
    scanner::bilibili::DispatchProvider dispatch{bili, {}, manualOptions()};
    scanner::flow::GameLogin login{official, bili, dispatch};

    static scanner::bilibili::DispatchOptions manualOptions() {
        scanner::bilibili::DispatchOptions options;
        options.manualDispatch = R"({"region_list":[{"name":"bb01"}]})";
        return options;
    }
};

void testSuccess() {
    ScriptedTransport transport;
    transport.push(verifyOk());
    transport.push(scanOk());
    transport.push(confirmOk());
    Fixture fixture(transport);
    const std::atomic_bool cancel{false};
    const auto result = fixture.login.run(biliAccount(), qrPayload(), cancel);

    CHECK(result.ok());
    CHECK(result.message.find("B服") != std::string::npos);
    CHECK(transport.requests.size() == 3); // verify + scan + confirm（dispatch 手动，不触网）

    // 顺序：先 verify（换会话），再 scan（标记），最后 confirm。
    CHECK(transport.requests[0].url.find("granter/login/v2/login") != std::string::npos);
    CHECK(transport.requests[0].body.find("channel_id") != std::string::npos);
    CHECK(transport.requests[1].url.find("/qrcode/scan") != std::string::npos);
    CHECK(transport.requests[2].url.find("/qrcode/confirm") != std::string::npos);

    // 防回归（真机 -105）：scan 与 confirm 的 device 必须一致（都取 combo 常量）。
    // 曾复用官服 markScanned，用本机 deviceId 扫码、confirm 用常量 → device 不匹配。
    {
        const QJsonObject scanBody =
            QJsonDocument::fromJson(QByteArray::fromStdString(transport.requests[1].body))
                .object();
        const QJsonObject confirmBody =
            QJsonDocument::fromJson(QByteArray::fromStdString(transport.requests[2].body))
                .object();
        CHECK(scanBody.value("device").toString() == "0000000000000000");
        CHECK(confirmBody.value("device").toString() == "0000000000000000");
        CHECK(scanBody.value("device").toString() == confirmBody.value("device").toString());
        CHECK(!scanBody.value("sign").toString().isEmpty()); // 上游 scan 也带 sign
    }

    // confirm payload：渠道字段 + dispatch 原文嵌入 ext。
    // 注意 raw/ext 是"字符串化的 JSON"，外层序列化时引号被转义（\"channel_id\"），
    // 所以这里按转义形式匹配。
    const std::string& body = transport.requests[2].body;
    CHECK(body.find("\\\"channel_id\\\":\\\"14\\\"") != std::string::npos);
    CHECK(body.find("\\\"account_type\\\":\\\"2\\\"") != std::string::npos);
    CHECK(body.find("combo-1") != std::string::npos);
    CHECK(body.find("token-1") != std::string::npos);
    CHECK(body.find("bb01") != std::string::npos); // dispatch 内容被嵌进 ext
    // asterisk_name 用账号昵称（真机发现：用固定常量会让游戏端显示
    // "崩坏3桌面扫码器用户"）。biliAccount() 的昵称是「B服账号」。
    CHECK(body.find("asterisk_name") != std::string::npos);
    CHECK(body.find("B服账号") != std::string::npos);
    CHECK(body.find("0123456789abcdef01234567") != std::string::npos); // ticket
}

void testVerifyFailure() {
    // 凭据被吊销：在标记扫码之前失败，游戏端不会看到"已扫未确认"的码。
    ScriptedTransport transport;
    transport.push(jsonResponse(envelope(-1, "登录状态失效")));
    Fixture fixture(transport);
    const std::atomic_bool cancel{false};
    const auto result = fixture.login.run(biliAccount(), qrPayload(), cancel);
    CHECK(result.code == scanner::flow::LoginResult::Code::AccountInvalid);
    CHECK(result.message.find("登录状态失效") != std::string::npos);
    CHECK(transport.requests.size() == 1); // 只有 verify，没有 scan/confirm
}

void testDispatchFailure() {
    // 社区源关闭 + 无手动 + 空缓存 → DispatchFailed，且不标记扫码。
    ScriptedTransport transport;
    transport.push(verifyOk());
    scanner::mihoyo::Client official(transport, "device-1");
    scanner::bilibili::Client bili(transport);
    scanner::bilibili::DispatchOptions options;
    options.allowCommunity = false;
    scanner::bilibili::DispatchProvider dispatch(bili, {}, options);
    const std::atomic_bool cancel{false};
    const auto result =
        scanner::flow::GameLogin(official, bili, dispatch).run(biliAccount(), qrPayload(), cancel);
    CHECK(result.code == scanner::flow::LoginResult::Code::DispatchFailed);
    CHECK(!result.message.empty());
    CHECK(transport.requests.size() == 1); // verify 之后即失败，未 scan
}

void testScanExpired() {
    ScriptedTransport transport;
    transport.push(verifyOk());
    transport.push(jsonResponse(envelope(-106, "expired")));
    Fixture fixture(transport);
    const std::atomic_bool cancel{false};
    const auto result = fixture.login.run(biliAccount(), qrPayload(), cancel);
    CHECK(result.code == scanner::flow::LoginResult::Code::Expired);
    CHECK(result.message.find("过期") != std::string::npos);
    CHECK(transport.requests.size() == 2); // 未进入 confirm
}

void testConfirmFailure() {
    ScriptedTransport transport;
    transport.push(verifyOk());
    transport.push(scanOk());
    transport.push(jsonResponse(envelope(-1, "确认被拒绝")));
    Fixture fixture(transport);
    const std::atomic_bool cancel{false};
    const auto result = fixture.login.run(biliAccount(), qrPayload(), cancel);
    CHECK(result.code == scanner::flow::LoginResult::Code::ConfirmRejected);
    CHECK(result.message.find("确认被拒绝") != std::string::npos);
}

void testCancelAndExpiry() {
    {
        // 已取消：一个请求都不发（连 verify 都不做）。
        ScriptedTransport transport;
        Fixture fixture(transport);
        const std::atomic_bool cancel{true};
        const auto result = fixture.login.run(biliAccount(), qrPayload(), cancel);
        CHECK(result.code == scanner::flow::LoginResult::Code::Cancelled);
        CHECK(transport.requests.empty());
    }
    {
        // 二维码过期：本地判断，不发请求。
        ScriptedTransport transport;
        Fixture fixture(transport);
        auto qr = qrPayload();
        qr.expiresAt = 1;
        const std::atomic_bool cancel{false};
        const auto result = fixture.login.run(biliAccount(), qr, cancel);
        CHECK(result.code == scanner::flow::LoginResult::Code::Expired);
        CHECK(transport.requests.empty());
    }
    {
        // 非崩坏3 的码：拒绝。
        ScriptedTransport transport;
        Fixture fixture(transport);
        auto qr = qrPayload();
        qr.game = scanner::Game::Genshin;
        const std::atomic_bool cancel{false};
        CHECK(fixture.login.run(biliAccount(), qr, cancel).code ==
              scanner::flow::LoginResult::Code::WrongGame);
        CHECK(transport.requests.empty());
    }
}

void testOfficialUnaffected() {
    // 官服账号仍走 passport 路径（不多发 B 服的 verify）。
    ScriptedTransport transport;
    transport.push(jsonResponse(envelope(
        0, QJsonObject{{"passport_qr_url",
                        QStringLiteral("https://user.mihoyo.com/login-platform/mobile.html"
                                       "?expire=1&tk=abc123&token_types=1#/login/qr")}})));
    transport.push(jsonResponse(envelope(0, QJsonObject{})));
    transport.push(jsonResponse(envelope(0, QJsonObject{})));
    Fixture fixture(transport);
    scanner::account::Account account = biliAccount();
    account.channel = scanner::account::Channel::Official;
    account.mid = "mid-1";
    account.stoken = "stoken-1";
    account.accessKey.clear();
    const std::atomic_bool cancel{false};
    const auto result = fixture.login.run(account, qrPayload(), cancel);
    CHECK(result.ok());
    CHECK(transport.requests.size() == 3); // scan + scanQRLogin + confirmQRLogin
    CHECK(transport.requests[0].url.find("/qrcode/scan") != std::string::npos);
    CHECK(transport.requests[1].url.find("/app/scanQRLogin") != std::string::npos);
    CHECK(transport.requests[2].url.find("/app/confirmQRLogin") != std::string::npos);
    CHECK(transport.requests[1].body.find("combo") == std::string::npos);
}

} // namespace

int main() {
    testSuccess();
    testVerifyFailure();
    testDispatchFailure();
    testScanExpired();
    testConfirmFailure();
    testCancelAndExpiry();
    testOfficialUnaffected();
    std::cout << "bili_login_flow_tests passed\n";
    return 0;
}
