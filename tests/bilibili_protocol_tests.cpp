// B 服协议客户端测试：MockTransport 断言 E1/E3/E4 请求形状（设计 §2.4）、
// 错误映射与敏感缓冲纪律。无网络访问。
// 注意：secret::clear 发生在 transport_.send(request) 返回之后、客户端函数返回之前，
// Transport::send(const Request&) 的观测窗口只覆盖发送前形状——"发送后已覆写"由
// 三件事共同保证：①本测试断言敏感数据确实流经被覆写的缓冲区；②secret::clear
// 的擦除语义单测；③客户端每个敏感请求后紧跟 clear 的固定模式（代码审查项）。
#include "bilibili/client.hpp"
#include "bilibili/sign.hpp"
#include "mihoyo/client.hpp"
#include "net/http.hpp"
#include "util/secret.hpp"

#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

using scanner::bilibili::comboSign;
using scanner::bilibili::kComboDevice;
using scanner::bilibili::kComboSalt;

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
        return response;
    }

    scanner::net::Request last; // 发送时刻的形状（覆写前）
    scanner::net::Response response;
};

QJsonObject envelope(int retcode, const QJsonObject& data) {
    QJsonObject root;
    root.insert("retcode", retcode);
    root.insert("message", QString());
    root.insert("data", data);
    return root;
}

QJsonObject envelope(int retcode, const char* message) {
    QJsonObject root;
    root.insert("retcode", retcode);
    root.insert("message", QString::fromUtf8(message));
    root.insert("data", QJsonObject{});
    return root;
}

scanner::net::Response jsonResponse(const QJsonObject& body) {
    scanner::net::Response response;
    response.status = 200;
    response.body = QJsonDocument(body).toJson(QJsonDocument::Compact).toStdString();
    return response;
}

QJsonObject parseBody(const std::string& body) {
    return QJsonDocument::fromJson(QByteArray::fromStdString(body)).object();
}

void testVerify() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.response = jsonResponse(envelope(0, QJsonObject{
                                                 {"open_id", "open-1"},
                                                 {"combo_id", "combo-1"},
                                                 {"combo_token", "token-abc123"},
                                             }));

    const auto session = client.verify("437470182", "vector_access_key_1");
    CHECK(session.ok());
    CHECK(session.value.openId == "open-1");
    CHECK(session.value.comboId == "combo-1");
    CHECK(session.value.comboToken == "token-abc123");

    CHECK(transport.last.url ==
          "https://api-sdk.mihoyo.com/bh3_cn/combo/granter/login/v2/login");
    CHECK(transport.last.post);
    const QJsonObject body = parseBody(transport.last.body);
    CHECK(body.value("app_id").toInt() == 1);
    CHECK(body.value("channel_id").toInt() == 14);
    CHECK(body.value("device").toString() == "0000000000000000");
    // uid 数字形态（上游一致）。
    const std::string data = body.value("data").toString().toStdString();
    CHECK(data.find("\"uid\":437470182") != std::string::npos);
    CHECK(data.find("vector_access_key_1") != std::string::npos);
    // 签名与发送的 data 字节一致（sign-what-you-send；键序无关）。
    const std::string sign = body.value("sign").toString().toStdString();
    const scanner::bilibili::Field signedFields[] = {
        {"app_id", "1"},
        {"channel_id", "14"},
        {"data", data},
        {"device", scanner::bilibili::kComboDevice},
    };
    CHECK(sign == comboSign(scanner::bilibili::kComboSalt, signedFields));
    // 敏感数据流经将被覆写的缓冲区（clear 语义见 testSecretClearWipes）。
    CHECK(transport.last.body.find("vector_access_key_1") != std::string::npos);
}

void testVerifyErrors() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    using Kind = scanner::mihoyo::ApiError::Kind;

    transport.response = jsonResponse(envelope(-1, "账号或密码错误"));
    auto result = client.verify("437470182", "k");
    CHECK(!result.ok());
    CHECK(result.error.kind == Kind::Server);
    CHECK(result.error.message == "账号或密码错误");

    transport.response = scanner::net::Response{};
    transport.response.error = "连接失败";
    result = client.verify("437470182", "k");
    CHECK(!result.ok() && result.error.kind == Kind::Transport);

    transport.response = scanner::net::Response{}; // 全新对象：清掉上一用例的 error 字段
    transport.response.status = 200;
    transport.response.body = "not-json";
    result = client.verify("437470182", "k");
    CHECK(!result.ok() && result.error.kind == Kind::Protocol);

    transport.response = jsonResponse(envelope(0, QJsonObject{
                                                 {"open_id", "o"},
                                                 {"combo_id", "c"},
                                             }));
    result = client.verify("437470182", "k");
    CHECK(!result.ok() && result.error.kind == Kind::Protocol);

    CHECK(!client.verify("12x", "k").ok());      // uid 非数字
    CHECK(!client.verify("", "k").ok());          // uid 空
    CHECK(!client.verify("437470182", "").ok());  // access_key 空
}

void testConfirm() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    transport.response = jsonResponse(envelope(0, QJsonObject{}));

    const scanner::bilibili::ComboSession session{"open-1", "combo-1", "token-abc123"};
    const std::string dispatch = R"({"region_list":[{"name":"test"}]})";
    const auto status = client.confirm("ticket-1", session, dispatch);
    CHECK(status.ok());

    CHECK(transport.last.url ==
          "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/confirm");
    CHECK(transport.last.post);
    const QJsonObject body = parseBody(transport.last.body);
    CHECK(body.value("app_id").toInt() == 1);
    CHECK(body.value("device").toString() == "0000000000000000");
    CHECK(body.value("ticket").toString() == "ticket-1");
    CHECK(body.value("ts").toDouble() > 1700000000.0); // 秒级时间戳
    // U2 修正（真机驱动）：confirm 必须带 sign，且签名输入里的 payload 是 Python
    // dict repr 形式（单引号）而非 JSON。用发送体里的实际字段重算签名比对。
    const std::string sign = body.value("sign").toString().toStdString();
    CHECK(!sign.empty());
    {
        const QJsonObject payloadObj = body.value("payload").toObject();
        const std::string payloadRepr =
            "{'raw':'" + payloadObj.value("raw").toString().toStdString() +
            "','proto':'Combo','ext':'" + payloadObj.value("ext").toString().toStdString() + "'}";
        const std::string tsText =
            QString::number(static_cast<qint64>(body.value("ts").toDouble())).toStdString();
        const scanner::bilibili::Field signedFields[] = {
            {"app_id", "1"},
            {"device", "0000000000000000"},
            {"payload", payloadRepr},
            {"ticket", "ticket-1"},
            {"ts", tsText},
        };
        const std::string expectSign =
            scanner::bilibili::comboSign(scanner::bilibili::kComboSalt, signedFields);
        CHECK(sign == expectSign);
    }

    const QJsonObject payload = body.value("payload").toObject();
    CHECK(payload.value("proto").toString() == "Combo");
    const QJsonObject raw =
        QJsonDocument::fromJson(payload.value("raw").toString().toUtf8()).object();
    CHECK(raw.value("heartbeat").toBool() == false);
    CHECK(raw.value("open_id").toString() == "open-1");
    CHECK(raw.value("device_id").toString() == "0000000000000000");
    CHECK(raw.value("app_id").toString() == "1");
    CHECK(raw.value("channel_id").toString() == "14");
    CHECK(raw.value("combo_token").toString() == "token-abc123");
    CHECK(raw.value("asterisk_name").toString() ==
          QString::fromUtf8(scanner::bilibili::kAsteriskName));
    CHECK(raw.value("combo_id").toString() == "combo-1");
    CHECK(raw.value("account_type").toString() == "2");

    const QJsonObject ext =
        QJsonDocument::fromJson(payload.value("ext").toString().toUtf8()).object();
    const QJsonObject extData = ext.value("data").toObject();
    CHECK(extData.value("accountType").toString() == "2");
    CHECK(extData.value("accountID").toString() == "open-1");
    CHECK(extData.value("accountToken").toString() == "token-abc123");
    CHECK(extData.value("dispatch").toString() ==
          QString::fromStdString(dispatch)); // dispatch 以字符串化 JSON 原文嵌入

    // combo_token 流经将被覆写的缓冲区。
    CHECK(transport.last.body.find("token-abc123") != std::string::npos);
}

void testConfirmErrors() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    const scanner::bilibili::ComboSession session{"open-1", "combo-1", "token-abc123"};
    using Kind = scanner::mihoyo::ApiError::Kind;

    transport.response = jsonResponse(envelope(-106, "ticket expired"));
    auto status = client.confirm("ticket-1", session, "{}");
    CHECK(!status.ok() && status.error.kind == Kind::Expired);

    transport.response = jsonResponse(envelope(-1, "参数错误"));
    status = client.confirm("ticket-1", session, "{}");
    CHECK(!status.ok() && status.error.kind == Kind::Server);

    transport.response = scanner::net::Response{};
    transport.response.error = "超时";
    status = client.confirm("ticket-1", session, "{}");
    CHECK(!status.ok() && status.error.kind == Kind::Transport);

    CHECK(!client.confirm("", session, "{}").ok()); // ticket 空
    CHECK(!client.confirm("ticket-1", {}, "{}").ok()); // 会话不完整
}

void testDispatch() {
    CapturingTransport transport;
    scanner::bilibili::Client client(transport);
    using Kind = scanner::mihoyo::ApiError::Kind;

    transport.response.status = 200;
    transport.response.body = R"({"region_list":[{"name":"bb01"}]})";
    const auto dispatch = client.queryDispatch("8.4.0", "oa-token-1");
    CHECK(dispatch.ok());
    CHECK(dispatch.value == transport.response.body);
    CHECK(transport.last.url ==
          "https://outer-dp-bb01.bh3.com/query_gameserver"
          "?version=8.4.0_gf_android_bilibili&token=oa-token-1");
    CHECK(!transport.last.post);

    transport.response.body = "";
    CHECK(!client.queryDispatch("8.4.0", "oa-token-1").ok());
    CHECK(!client.queryDispatch("", "oa-token-1").ok());

    transport.response.status = 500;
    transport.response.body = "x";
    auto failed = client.queryDispatch("8.4.0", "oa-token-1");
    CHECK(!failed.ok() && failed.error.kind == Kind::Http);
}

void testSecretClearWipes() {
    std::string value = "vector_access_key_1";
    scanner::secret::clear(value);
    CHECK(value.empty());
    std::vector<unsigned char> bytes{'a', 'b'};
    scanner::secret::clear(bytes);
    CHECK(bytes.empty());
}

} // namespace

int main() {
    testVerify();
    testVerifyErrors();
    testConfirm();
    testConfirmErrors();
    testDispatch();
    testSecretClearWipes();
    std::cout << "bilibili_protocol_tests passed\n";
    return 0;
}
