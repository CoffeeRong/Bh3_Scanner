// B 服添加账号协议测试：E5（rsa/登录/验证码种子）与 E6（昵称）的请求形状、
// 签名一致性与错误映射。MockTransport，无网络。
// 表单为 k=v& 顺序对（pwd 值 percent-encoded，其余原样——上游行为），
// 签名用排序后的原值串联，测试从发送体反解字段后重算签名比对。
#include "bilibili/client.hpp"
#include "bilibili/sign.hpp"
#include "net/http.hpp"
#include "net/url.hpp"

#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using scanner::bilibili::biliFormSign;
using scanner::bilibili::kBiliSalt;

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

// 一个真实可用的 1024-bit 公钥（加密路径需要能成功；仅测试用）。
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

// 解析表单体：k=v& 对（pwd 为 percent-encoded，解码还原）+ 末尾 sign。
std::map<std::string, std::string> parseForm(const std::string& body, std::string& sign) {
    std::map<std::string, std::string> fields;
    std::size_t begin = 0;
    while (begin < body.size()) {
        const std::size_t amp = body.find('&', begin);
        const std::string pair = body.substr(
            begin, amp == std::string::npos ? std::string::npos : amp - begin);
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            const std::string key = pair.substr(0, eq);
            std::string value = pair.substr(eq + 1);
            if (key == "pwd") {
                const auto decoded = scanner::net::percentDecode(value);
                CHECK(decoded.has_value());
                value = *decoded;
            }
            fields[key] = value;
        }
        if (amp == std::string::npos) break;
        begin = amp + 1;
    }
    sign = fields.count("sign") != 0 ? fields["sign"] : std::string();
    fields.erase("sign");
    return fields;
}

void checkSignMatches(const std::string& body) {
    std::string sign;
    const auto fields = parseForm(body, sign);
    CHECK(!sign.empty());
    std::vector<scanner::bilibili::Field> views;
    for (const auto& item : fields) views.push_back({item.first, item.second});
    CHECK(sign == biliFormSign(kBiliSalt, views)); // 反解字段重算签名（sign-what-you-send）
}

void checkHasHeader(const std::vector<std::pair<std::string, std::string>>& headers,
                    const std::string& key, const std::string& value) {
    bool found = false;
    for (const auto& header : headers) {
        if (header.first == key && header.second == value) found = true;
    }
    CHECK(found);
}

void testFetchRsaSeed() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.responses.push_back(jsonBody(jsonOf(
        R"({"code":0,"rsa_key":"-----BEGIN PUBLIC KEY-----","hash":"hash-1"})")));

    const auto seed = client.fetchRsaSeed();
    CHECK(seed.ok());
    CHECK(seed.value.hash == "hash-1");
    CHECK(seed.value.pemPublicKey.find("-----BEGIN PUBLIC KEY-----") != std::string::npos);
    CHECK(transport.last.url ==
          "https://line1-sdk-center-login-sh.biligame.net/api/client/rsa");
    CHECK(transport.last.post);
    checkSignMatches(transport.last.body);
    CHECK(transport.last.body.find("timestamp=") != std::string::npos);
    CHECK(transport.last.body.find("client_timestamp=") != std::string::npos);
    checkHasHeader(transport.last.headers, "Content-Type",
                   "application/x-www-form-urlencoded");
    checkHasHeader(transport.last.headers, "User-Agent", "Mozilla/5.0 BSGameSDK");
}

void testLoginSuccess() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.responses.push_back(jsonBody(QJsonObject{
        {"code", 0},
        {"rsa_key", QString::fromUtf8(kTestPem)},
        {"hash", "hash-1"},
    }));
    transport.responses.push_back(
        jsonBody(jsonOf(R"({"code":0,"uid":437470182,"access_key":"ak-1"})")));

    const auto outcome = client.login("acct-1", "pw-1");
    CHECK(outcome.ok());
    CHECK(outcome.value.kind == scanner::bilibili::LoginOutcome::Kind::Credentials);
    CHECK(outcome.value.uid == "437470182");
    CHECK(outcome.value.accessKey == "ak-1");
    CHECK(transport.calls.size() == 2); // rsa + login
    CHECK(transport.last.url ==
          "https://line1-sdk-center-login-sh.biligame.net/api/client/login");
    checkSignMatches(transport.last.body);

    std::string sign;
    const auto fields = parseForm(transport.last.body, sign);
    CHECK(fields.at("user_id") == "acct-1");
    CHECK(!fields.at("pwd").empty()); // parseForm 已 percent-decode 还原密文
    CHECK(fields.at("pwd") != transport.last.body.substr(
                                  transport.last.body.find("pwd=") + 4,
                                  fields.at("pwd").size())); // 表单里是编码形态
}

void testLoginCaptchaRequired() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.responses.push_back(jsonBody(QJsonObject{
        {"code", 0},
        {"rsa_key", QString::fromUtf8(kTestPem)},
        {"hash", "hash-1"},
    }));
    transport.responses.push_back(jsonBody(jsonOf(R"({"code":1001,"message":"需要验证"})")));
    transport.responses.push_back(jsonBody(jsonOf(
        R"({"code":0,"gt":"gt-1","challenge":"ch-1","gt_user_id":"u-1"})")));

    const auto outcome = client.login("acct-1", "pw-1");
    CHECK(outcome.ok());
    CHECK(outcome.value.kind == scanner::bilibili::LoginOutcome::Kind::CaptchaRequired);
    CHECK(outcome.value.gt == "gt-1");
    CHECK(outcome.value.challenge == "ch-1");
    CHECK(outcome.value.gtUserId == "u-1");
    CHECK(transport.calls.size() == 3); // rsa + login + start_captcha
    CHECK(transport.calls[2].url ==
          "https://line1-sdk-center-login-sh.biligame.net/api/client/start_captcha");
}

void testLoginWithAnswer() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.responses.push_back(jsonBody(QJsonObject{
        {"code", 0},
        {"rsa_key", QString::fromUtf8(kTestPem)},
        {"hash", "hash-1"},
    }));
    transport.responses.push_back(
        jsonBody(jsonOf(R"({"code":0,"uid":437470182,"access_key":"ak-1"})")));

    const scanner::bilibili::CaptchaAnswer answer{"ch-1", "u-1", "val-1"};
    const auto outcome = client.login("acct-1", "pw-1", answer);
    CHECK(outcome.ok());
    CHECK(outcome.value.kind == scanner::bilibili::LoginOutcome::Kind::Credentials);
    CHECK(outcome.value.accessKey == "ak-1");
    CHECK(transport.calls.size() == 2); // 带答案不触发 start_captcha
    CHECK(transport.last.body.find("challenge=ch-1") != std::string::npos);
    CHECK(transport.last.body.find("validate=val-1") != std::string::npos);
    CHECK(transport.last.body.find("seccode=val-1|jordan") != std::string::npos);
    CHECK(transport.last.body.find("gt_user_id=u-1") != std::string::npos);
}

void testLoginFailureAfterAnswer() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.responses.push_back(jsonBody(QJsonObject{
        {"code", 0},
        {"rsa_key", QString::fromUtf8(kTestPem)},
        {"hash", "hash-1"},
    }));
    transport.responses.push_back(jsonBody(jsonOf(R"({"code":-1,"message":"密码错误"})")));

    const scanner::bilibili::CaptchaAnswer answer{"ch-1", "u-1", "val-1"};
    const auto outcome = client.login("acct-1", "pw-1", answer);
    CHECK(outcome.ok()); // 传输层成功
    CHECK(outcome.value.kind == scanner::bilibili::LoginOutcome::Kind::Failure);
    CHECK(outcome.value.message == "密码错误");
}

void testLoginInvalidPem() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.responses.push_back(
        jsonBody(jsonOf(R"({"code":0,"rsa_key":"garbage","hash":"hash-1"})")));
    const auto outcome = client.login("acct-1", "pw-1");
    // 协议级失败（种子响应内容异常）以 Result failure 传播，而非 LoginOutcome::Failure。
    CHECK(!outcome.ok());
    CHECK(outcome.error.message.find("公钥") != std::string::npos);
}

void testNickname() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.responses.push_back(jsonBody(jsonOf(R"({"code":0,"uname":"测试昵称"})")));
    const auto name = client.nickname("437470182", "ak-1");
    CHECK(name.has_value());
    CHECK(*name == "测试昵称");
    CHECK(transport.last.url ==
          "https://line1-sdk-center-login-sh.biligame.net/api/client/user.info");
    checkSignMatches(transport.last.body);
    CHECK(transport.last.body.find("ak-1") != std::string::npos); // 流经将被覆写的缓冲区
    CHECK(transport.last.body.find("uid=437470182") != std::string::npos);

    transport.responses.push_back(jsonBody(jsonOf(R"({"code":-1})")));
    CHECK(!client.nickname("437470182", "ak-1").has_value());
}

} // namespace

int main() {
    testFetchRsaSeed();
    testLoginSuccess();
    testLoginCaptchaRequired();
    testLoginWithAnswer();
    testLoginFailureAfterAnswer();
    testLoginInvalidPem();
    testNickname();
    std::cout << "bilibili_login_tests passed\n";
    return 0;
}
