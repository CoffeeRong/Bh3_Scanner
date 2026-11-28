// Protocol tests: exercise the miHoYo client, URL helpers and the encrypted
// account store against an in-memory transport. No network access happens here.
#include "account/model.hpp"
#include "account/store.hpp"
#include "flow/add_account.hpp"
#include "flow/login_flow.hpp"
#include "bilibili/client.hpp"
#include "bilibili/dispatch.hpp"
#include "mihoyo/client.hpp"
#include "net/http.hpp"
#include "net/url.hpp"
#include "test_temp.hpp"
#include "util/text.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <deque>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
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

class FakeTransport final : public scanner::net::Transport {
public:
    scanner::net::Response send(const scanner::net::Request& request) override {
        last = request;
        return response;
    }

    scanner::net::Request last;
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

void testUrl() {
    using namespace scanner::net;
    CHECK(percentEncode("a b&c/d") == "a%20b%26c%2Fd");
    CHECK(percentEncode("AZaz09-._~") == "AZaz09-._~");

    const auto decoded = percentDecode("a%20b%26c%2Fd");
    CHECK(decoded.has_value());
    CHECK(*decoded == "a b&c/d");
    CHECK(!percentDecode("%zz").has_value());
    CHECK(!percentDecode("%2").has_value());
    CHECK(!percentDecode("%00").has_value());

    const auto parts = parseUrl("https://user.mihoyo.com/x?ticket=abc&app_id=1");
    CHECK(parts.has_value());
    CHECK(parts->scheme == "https");
    CHECK(parts->host == "user.mihoyo.com");
    CHECK(parts->path == "/x");
    CHECK(queryValue(parts->query, "ticket") == std::optional<std::string>("abc"));
    CHECK(queryValue(parts->query, "app_id") == std::optional<std::string>("1"));
    CHECK(!queryValue(parts->query, "missing").has_value());
    CHECK(!parseUrl("file:///c:/x").has_value());
    CHECK(!parseUrl("https://host").has_value());

    // The fragment is client-side only: it must not leak into the query, so
    // the last query parameter keeps its exact value.
    const auto withFragment =
        parseUrl("https://user.mihoyo.com/login-platform/mobile.html?expire=1&tk=abc&token_types=1#/login/qr");
    CHECK(withFragment.has_value());
    CHECK(withFragment->path == "/login-platform/mobile.html");
    CHECK(queryValue(withFragment->query, "token_types") == std::optional<std::string>("1"));
    CHECK(queryValue(withFragment->query, "tk") == std::optional<std::string>("abc"));
}

void testCreateQr() {
    FakeTransport transport;
    scanner::mihoyo::Client client(transport, "device-1");

    transport.response = jsonResponse(envelope(
        0, QJsonObject{{"url", "https://user.mihoyo.com/qr_code_in_game.html?app_id=1&biz_key="
                                "bh3_cn&ticket=0123456789abcdef01234567&expire=2000000000"}}));
    const auto qr = client.createLoginQr(scanner::Game::Honkai3);
    CHECK(qr.ok());
    CHECK(qr.value.ticket == "0123456789abcdef01234567");
    CHECK(transport.last.url ==
          "https://hk4e-sdk.mihoyo.com/hk4e_cn/combo/panda/qrcode/fetch");
    CHECK(transport.last.body.find("\"app_id\":1") != std::string::npos);
    CHECK(transport.last.body.find("device-1") != std::string::npos);

    transport.response = jsonResponse(envelope(0, QJsonObject{{"url", "https://evil/x"}}));
    const auto bad = client.createLoginQr(scanner::Game::Honkai3);
    CHECK(!bad.ok());
    CHECK(bad.error.kind == scanner::mihoyo::ApiError::Kind::Protocol);

    transport.response = jsonResponse(envelope(-1, QJsonObject{}));
    const auto failed = client.createLoginQr(scanner::Game::Honkai3);
    CHECK(!failed.ok());
    CHECK(failed.error.kind == scanner::mihoyo::ApiError::Kind::Server);
}

void testQuery() {
    FakeTransport transport;
    scanner::mihoyo::Client client(transport, "device-1");

    transport.response = jsonResponse(envelope(0, QJsonObject{{"stat", "Init"}}));
    const auto init = client.queryLoginQr(scanner::Game::Honkai3, "0123456789abcdef01234567");
    CHECK(init.ok());
    CHECK(init.value.stat == scanner::mihoyo::QrStat::Init);

    // Upstream nests the account JSON inside payload.raw as an escaped string.
    transport.response = jsonResponse(envelope(
        0, QJsonObject{{"stat", "Confirmed"},
                       {"payload", QJsonObject{{"proto", "Account"},
                                                {"raw", "{\"uid\":\"123456789\",\"token\":\"gt-9\"}"}}}}));
    const auto confirmed = client.queryLoginQr(scanner::Game::Honkai3, "0123456789abcdef01234567");
    CHECK(confirmed.ok());
    CHECK(confirmed.value.stat == scanner::mihoyo::QrStat::Confirmed);
    CHECK(confirmed.value.uid == "123456789");
    CHECK(confirmed.value.gameToken == "gt-9");

    // A flat payload object (uid/token at the top level) is accepted as well.
    transport.response = jsonResponse(envelope(
        0, QJsonObject{{"stat", "Confirmed"},
                       {"payload", QJsonObject{{"uid", "42"}, {"token", "tok_2"}}}}));
    const auto flat = client.queryLoginQr(scanner::Game::Honkai3, "0123456789abcdef01234567");
    CHECK(flat.ok());
    CHECK(flat.value.uid == "42");
    CHECK(flat.value.gameToken == "tok_2");

    transport.response = jsonResponse(envelope(-106, QJsonObject{}));
    const auto expired = client.queryLoginQr(scanner::Game::Honkai3, "0123456789abcdef01234567");
    CHECK(!expired.ok());
    CHECK(expired.error.kind == scanner::mihoyo::ApiError::Kind::Expired);
}

void testExchangeAndConfirm() {
    FakeTransport transport;
    scanner::mihoyo::Client client(transport, "device-1");

    transport.response = jsonResponse(envelope(
        0, QJsonObject{{"user_info", QJsonObject{{"mid", "mid-1"}}},
                       {"token", QJsonObject{{"token", "stoken-1"}}}}));
    const auto stoken = client.exchangeGameToken("123456789", "gt-9");
    CHECK(stoken.ok());
    CHECK(stoken.value.mid == "mid-1");
    CHECK(stoken.value.stoken == "stoken-1");
    CHECK(transport.last.url ==
          "https://api-takumi.mihoyo.com/account/ma-cn-session/app/getTokenByGameToken");
    CHECK(transport.last.body.find("gt-9") != std::string::npos);

    transport.response = jsonResponse(envelope(0, QJsonObject{{"game_token", "gt-new"}}));
    const auto gameToken = client.gameToken("stoken-1", "mid-1");
    CHECK(gameToken.ok());
    CHECK(gameToken.value == "gt-new");
    CHECK(transport.last.url.find("stoken=stoken-1") != std::string::npos);
    CHECK(transport.last.url.find("mid=mid-1") != std::string::npos);

    transport.response = jsonResponse(
        envelope(0, QJsonObject{{"passport_qr_url",
                                 QStringLiteral("https://user.mihoyo.com/login-platform/mobile.html"
                                                "?expire=2000000000&tk=abc123&token_types=1"
                                                "#/login/qr")}}));
    const auto scanned = client.markScanned(scanner::Game::Honkai3, "0123456789abcdef01234567");
    CHECK(scanned.ok());
    CHECK(scanned.value.find("tk=abc123") != std::string::npos);
    CHECK(transport.last.url ==
          "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/scan");
    CHECK(transport.last.body.find("\"passport_app_id\":\"dw9y09jqjpxc\"") != std::string::npos);
    CHECK(transport.last.body.find("\"ticket\":\"0123456789abcdef01234567\"") != std::string::npos);

    // The confirmation goes through the passport endpoints with the stoken
    // cookie — two requests with the same ticket body (upstream shape).
    transport.response = jsonResponse(envelope(0, QJsonObject{}));
    const auto confirmed = client.confirmLogin(
        "https://user.mihoyo.com/login-platform/mobile.html"
        "?expire=2000000000&tk=abc123&token_types=1#/login/qr",
        "stoken-value", "mid-1");
    CHECK(confirmed.ok());
    CHECK(transport.last.url.find("/app/confirmQRLogin") != std::string::npos);
    CHECK(transport.last.body.find("\"ticket\":\"abc123\"") != std::string::npos);
    CHECK(transport.last.body.find("\"token_types\":[\"1\"]") != std::string::npos);
    {
        bool sawCookie = false;
        for (const auto& [name, value] : transport.last.headers) {
            if (name == "Cookie") {
                sawCookie = value == "stoken=stoken-value;mid=mid-1";
            }
        }
        CHECK(sawCookie);
    }

    // A dead login state surfaces with an actionable message instead of the
    // raw server wording.
    transport.response = jsonResponse(envelope(-100, "登录状态失效，请重新登录"));
    const auto invalid = client.confirmLogin(
        "https://user.mihoyo.com/login-platform/mobile.html"
        "?expire=2000000000&tk=abc123&token_types=1#/login/qr",
        "stoken-value", "mid-1");
    CHECK(!invalid.ok());
    CHECK(invalid.error.message == "账号登录态已失效，请移除后重新添加该账号");

    // A confirmation address without a ticket fails closed.
    const auto broken = client.confirmLogin("https://user.mihoyo.com/login-platform/mobile.html",
                                            "stoken-value", "mid-1");
    CHECK(!broken.ok());
    CHECK(broken.error.kind == scanner::mihoyo::ApiError::Kind::Protocol);
}

void testStore() {
    const auto dir = test_support::makeScratchDir(L"protocol-store");
    const auto file = dir / "accounts.dat";

    scanner::account::Account account;
    account.id = "11111111-1111-4111-8111-111111111111";
    account.uid = "123456789";
    account.mid = "mid-1";
    account.stoken = "stoken-value";
    account.nickname = "Nick";
    account.note = "note";
    account.channel = scanner::account::Channel::Official;
    account.createdAt = 1700000000;

    scanner::account::Store store(file);
    std::string error;
    CHECK(store.save({account}, error));

    {
        std::ifstream in(file, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
        CHECK(!bytes.empty());
        CHECK(bytes.find("stoken-value") == std::string::npos);
        CHECK(bytes.find("123456789") == std::string::npos);
    }

    const auto loaded = store.load();
    CHECK(loaded.ok);
    CHECK(!loaded.missing);
    CHECK(!loaded.damaged);
    CHECK(loaded.accounts.size() == 1);
    CHECK(loaded.accounts[0].uid == "123456789");
    CHECK(loaded.accounts[0].stoken == "stoken-value");
    CHECK(loaded.accounts[0].nickname == "Nick");
    CHECK(loaded.accounts[0].note == "note");
    CHECK(loaded.accounts[0].id == account.id);

    scanner::account::Store missingStore(dir / "missing.dat");
    const auto missing = missingStore.load();
    CHECK(missing.ok);
    CHECK(missing.missing);

    const auto badFile = dir / "bad.dat";
    {
        std::ofstream out(badFile, std::ios::binary);
        out << "not-a-dpapi-blob";
    }
    scanner::account::Store badStore(badFile);
    const auto damaged = badStore.load();
    CHECK(!damaged.ok);
    CHECK(damaged.damaged);
    CHECK(!damaged.error.empty());

    test_support::removeScratchDir(dir);
}

// Serves a fixed script of responses so a multi-request flow can be driven
// without a network.
class ScriptedTransport final : public scanner::net::Transport {
public:
    explicit ScriptedTransport(std::deque<scanner::net::Response> script)
        : script_(std::move(script)) {}

    scanner::net::Response send(const scanner::net::Request& request) override {
        requests.push_back(request);
        if (script_.empty()) return {};
        scanner::net::Response response = script_.front();
        script_.pop_front();
        return response;
    }

    std::vector<scanner::net::Request> requests;

private:
    std::deque<scanner::net::Response> script_;
};

// 登录流程夹具：GameLogin 按渠道分发后需要两个 client + dispatch 提供者。
// 测试统一用空缓存路径 + 空选项（官服路径不会触达 dispatch）。
struct LoginParts {
    explicit LoginParts(scanner::mihoyo::Client& official, scanner::net::Transport& transport)
        : bili(transport),
          dispatch(bili, std::filesystem::path(), scanner::bilibili::DispatchOptions{}),
          login(official, bili, dispatch) {}

    scanner::bilibili::Client bili;
    scanner::bilibili::DispatchProvider dispatch;
    scanner::flow::GameLogin login;
};

LoginParts fixture(scanner::mihoyo::Client& official, scanner::net::Transport& transport) {
    return LoginParts(official, transport);
}

void testGameLogin() {
    const scanner::net::Response ok = jsonResponse(envelope(0, QJsonObject{}));
    const scanner::net::Response scanned = jsonResponse(envelope(
        0, QJsonObject{{"passport_qr_url",
                        QStringLiteral("https://user.mihoyo.com/login-platform/mobile.html"
                                       "?expire=2000000000&tk=abc123&token_types=1#/login/qr")}}));

    scanner::account::Account account;
    account.id = "11111111-1111-4111-8111-111111111111";
    account.uid = "123456789";
    account.mid = "mid-1";
    account.stoken = "stoken-value";
    account.channel = scanner::account::Channel::Official;

    scanner::QrPayload qr;
    qr.game = scanner::Game::Honkai3;
    qr.ticket = "0123456789abcdef01234567";
    qr.expiresAt = scanner::text::nowSeconds() + 300;

    {
        ScriptedTransport transport({scanned, ok, ok});
        scanner::mihoyo::Client client(transport, "device-1");
        scanner::bilibili::Client biliClient(transport);
        scanner::bilibili::DispatchProvider dispatchProvider(
            biliClient, std::filesystem::path(), scanner::bilibili::DispatchOptions{});
        const std::atomic_bool cancel{false};
        const auto result =
            scanner::flow::GameLogin(client, biliClient, dispatchProvider).run(account, qr, cancel);
        CHECK(result.ok());
        CHECK(transport.requests.size() == 3);
        CHECK(transport.requests[0].url.find("/qrcode/scan") != std::string::npos);
        CHECK(transport.requests[1].url.find("/app/scanQRLogin") != std::string::npos);
        CHECK(transport.requests[1].body.find("\"ticket\":\"abc123\"") != std::string::npos);
        CHECK(transport.requests[2].url.find("/app/confirmQRLogin") != std::string::npos);
    }

    {
        // B 服账号缺 access_key：参数校验阶段就拒绝，不发任何请求
        // （0.4.x 的"整个 B 服被拒绝"已由 M3 的渠道分发取代）。
        scanner::account::Account bili = account;
        bili.channel = scanner::account::Channel::Bilibili;
        bili.stoken.clear();
        bili.mid.clear();
        ScriptedTransport transport({});
        scanner::mihoyo::Client client(transport, "device-1");
        scanner::bilibili::Client biliClient(transport);
        scanner::bilibili::DispatchProvider dispatchProvider(
            biliClient, std::filesystem::path(), scanner::bilibili::DispatchOptions{});
        const std::atomic_bool cancel{false};
        const auto result =
            scanner::flow::GameLogin(client, biliClient, dispatchProvider).run(bili, qr, cancel);
        CHECK(result.code == scanner::flow::LoginResult::Code::AccountInvalid);
        CHECK(transport.requests.empty());
    }

    {
        scanner::QrPayload other = qr;
        other.game = scanner::Game::Genshin;
        ScriptedTransport transport({});
        scanner::mihoyo::Client client(transport, "device-1");
        scanner::bilibili::Client biliClient(transport);
        scanner::bilibili::DispatchProvider dispatchProvider(
            biliClient, std::filesystem::path(), scanner::bilibili::DispatchOptions{});
        const std::atomic_bool cancel{false};
        CHECK(scanner::flow::GameLogin(client, biliClient, dispatchProvider)
                  .run(account, other, cancel)
                  .code == scanner::flow::LoginResult::Code::WrongGame);
        CHECK(transport.requests.empty());
    }

    {
        scanner::QrPayload stale = qr;
        stale.expiresAt = 1;
        ScriptedTransport transport({});
        scanner::mihoyo::Client client(transport, "device-1");
        const std::atomic_bool cancel{false};
        CHECK(fixture(client, transport).login.run(account, stale, cancel).code ==
              scanner::flow::LoginResult::Code::Expired);
        CHECK(transport.requests.empty());
    }

    {
        // A cancelled flow never touches the network.
        ScriptedTransport transport({});
        scanner::mihoyo::Client client(transport, "device-1");
        const std::atomic_bool cancel{true};
        CHECK(fixture(client, transport).login.run(account, qr, cancel).code ==
              scanner::flow::LoginResult::Code::Cancelled);
        CHECK(transport.requests.empty());
    }

    {
        // The scan request is rejected by the server.
        ScriptedTransport transport({jsonResponse(envelope(1, QJsonObject{}))});
        scanner::mihoyo::Client client(transport, "device-1");
        const std::atomic_bool cancel{false};
        CHECK(fixture(client, transport).login.run(account, qr, cancel).code ==
              scanner::flow::LoginResult::Code::ScanRejected);
        CHECK(transport.requests.size() == 1);
    }

    {
        // An expired ticket reported while confirming surfaces as Expired.
        ScriptedTransport transport({scanned, ok, jsonResponse(envelope(-106, QJsonObject{}))});
        scanner::mihoyo::Client client(transport, "device-1");
        const std::atomic_bool cancel{false};
        CHECK(fixture(client, transport).login.run(account, qr, cancel).code ==
              scanner::flow::LoginResult::Code::Expired);
    }
}

void testAddAccount() {
    const auto now = scanner::text::nowSeconds();
    // Passport QRLogin shape (verified against the live API on 2026-11-27):
    // createQRLogin returns a login-platform URL plus a ticket, and a Confirmed
    // query carries user_info.aid/mid and tokens[?].token_type==1 = stoken.
    const auto passportUrl = [&now](std::string_view tk) {
        return "https://user.mihoyo.com/login-platform/mobile.html?expire=" +
               std::to_string(now + 120) + "&tk=" + std::string(tk) + "&token_types=1#/login/qr";
    };
    const QJsonObject fetched{
        {"url", QString::fromStdString(passportUrl("11111111-2222-4333-8444-555555555555"))},
        {"ticket", "11111111-2222-4333-8444-555555555555"}};
    const QJsonObject refreshedFetched{
        {"url", QString::fromStdString(passportUrl("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"))},
        {"ticket", "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"}};
    const QJsonObject created{{"status", "Created"}};
    const QJsonObject scanned{{"status", "Scanned"}};
    const QJsonObject confirmed{
        {"status", "Confirmed"},
        {"user_info", QJsonObject{{"aid", "123456789"}, {"mid", "mid-9"}}},
        {"tokens", QJsonArray{QJsonObject{{"token_type", 1}, {"token", "stoken-9"}}}}};
    const QJsonObject nicknameResponse{
        {"user_info", QJsonObject{{"nickname", QStringLiteral("旅行者")}}}};

    {
        // create -> query(Created) -> query(Scanned) -> query(Confirmed) -> nickname
        ScriptedTransport transport({
            jsonResponse(envelope(0, fetched)),
            jsonResponse(envelope(0, created)),
            jsonResponse(envelope(0, scanned)),
            jsonResponse(envelope(0, confirmed)),
            jsonResponse(envelope(0, nicknameResponse)),
        });
        scanner::mihoyo::Client client(transport, "device-1");
        std::atomic_bool cancel{false};
        std::vector<scanner::flow::AddAccountEvent::Kind> events;
        std::string error;
        scanner::flow::AddAccountSession session(client, cancel, 1);
        const auto account = session.run(
            scanner::Game::Honkai3,
            [&events](const scanner::flow::AddAccountEvent& event) { events.push_back(event.kind); },
            error);

        CHECK(account.has_value());
        CHECK(error.empty());
        CHECK(account->uid == "123456789");
        CHECK(account->mid == "mid-9");
        CHECK(account->stoken == "stoken-9");
        CHECK(account->channel == scanner::account::Channel::Official);
        CHECK(account->nickname == "旅行者");
        CHECK(!account->id.empty());
        CHECK(account->createdAt >= now);
        CHECK(!events.empty());
        CHECK(events.front() == scanner::flow::AddAccountEvent::Kind::QrReady);
        CHECK(transport.requests.size() == 5);
        CHECK(transport.requests[0].url.find("/createQRLogin") != std::string::npos);
        CHECK(transport.requests[0].headers.end() !=
              std::find_if(transport.requests[0].headers.begin(),
                           transport.requests[0].headers.end(),
                           [](const auto& header) {
                               return header.first == "x-rpc-app_id" &&
                                      header.second == "dw9y09jqjpxc";
                           }));
        CHECK(transport.requests[1].url.find("/queryQRLoginStatus") != std::string::npos);
        CHECK(transport.requests[4].url.find("getUserFullInfo") != std::string::npos);
    }

    {
        // The server retires an unscanned ticket after ~110 s (measured) even
        // though the URL's expire parameter claims hours: the session must
        // re-fetch and emit a second QrReady instead of failing. The passport
        // query reports a dead ticket as a non-zero retcode (-3501 observed).
        ScriptedTransport transport({
            jsonResponse(envelope(0, fetched)),
            jsonResponse(envelope(-3501, QJsonObject{})),
            jsonResponse(envelope(0, refreshedFetched)),
            jsonResponse(envelope(0, confirmed)),
            jsonResponse(envelope(0, nicknameResponse)),
        });
        scanner::mihoyo::Client client(transport, "device-1");
        std::atomic_bool cancel{false};
        std::vector<scanner::flow::AddAccountEvent> events;
        std::string error;
        scanner::flow::AddAccountSession session(client, cancel, 1);
        const auto account = session.run(
            scanner::Game::Honkai3,
            [&events](const scanner::flow::AddAccountEvent& event) { events.push_back(event); },
            error);

        CHECK(account.has_value());
        CHECK(error.empty());
        CHECK(account->stoken == "stoken-9");
        int qrReady = 0;
        for (const auto& event : events) {
            if (event.kind == scanner::flow::AddAccountEvent::Kind::QrReady) {
                ++qrReady;
                // The countdown must reflect the measured ticket lifetime, not
                // the expire parameter of the URL.
                CHECK(event.expiresAt <= now + 115);
            }
        }
        CHECK(qrReady == 2);
        CHECK(transport.requests.size() == 5);
        CHECK(transport.requests[0].url.find("/createQRLogin") != std::string::npos);
        CHECK(transport.requests[1].url.find("/queryQRLoginStatus") != std::string::npos);
        CHECK(transport.requests[2].url.find("/createQRLogin") != std::string::npos);
    }

    {
        // A non-"ticket dead" server error (-3001 参数不合法, observed when the
        // request body is malformed) must NOT rotate the QR: it surfaces after
        // three retries with the server's own message, instead of hammering
        // createQRLogin into a rate limit.
        ScriptedTransport transport({
            jsonResponse(envelope(0, fetched)),
            jsonResponse(envelope(-3001, "参数不合法")),
            jsonResponse(envelope(-3001, "参数不合法")),
            jsonResponse(envelope(-3001, "参数不合法")),
        });
        scanner::mihoyo::Client client(transport, "device-1");
        std::atomic_bool cancel{false};
        std::string error;
        scanner::flow::AddAccountSession session(client, cancel, 1);
        CHECK(!session.run(scanner::Game::Honkai3, {}, error).has_value());
        CHECK(error == "参数不合法");
        CHECK(transport.requests.size() == 4);
        CHECK(transport.requests[0].url.find("/createQRLogin") != std::string::npos);
        for (int i = 1; i <= 3; ++i) {
            CHECK(transport.requests[i].url.find("/queryQRLoginStatus") != std::string::npos);
        }
    }

    {
        // Cancelling stops the flow before the user ever scans.
        ScriptedTransport transport({jsonResponse(envelope(0, fetched))});
        scanner::mihoyo::Client client(transport, "device-1");
        std::atomic_bool cancel{true};
        std::string error;
        scanner::flow::AddAccountSession session(client, cancel, 1);
        CHECK(!session.run(scanner::Game::Honkai3, {}, error).has_value());
        CHECK(error == "已取消");
    }

    {
        // Only 崩坏3 accounts can be added.
        ScriptedTransport transport({});
        scanner::mihoyo::Client client(transport, "device-1");
        std::atomic_bool cancel{false};
        std::string error;
        scanner::flow::AddAccountSession session(client, cancel, 1);
        CHECK(!session.run(scanner::Game::Genshin, {}, error).has_value());
        CHECK(transport.requests.empty());
    }
}

void testMask() {
    CHECK(scanner::text::maskUid("123456789") == "123***89");
    CHECK(scanner::text::maskUid("12345") == "*****");
    CHECK(scanner::text::isDigits("123456"));
    CHECK(!scanner::text::isDigits("12a"));
    CHECK(scanner::text::isSafeToken("tok-ABC.123=xyz"));
    CHECK(!scanner::text::isSafeToken("bad token"));
    CHECK(scanner::text::sanitize("a\nb\tc") == "abc");
}

} // namespace

int main(int argc, char** argv) {
    // Optional filter keeps it easy to isolate one test while debugging.
    const std::string only = argc > 1 ? argv[1] : std::string();
    std::string stage = "setup";
    try {
        if (only == "mask") {
            stage = "mask";
            testMask();
            std::puts("mask ok");
            return 0;
        }
        if (only == "add") {
            stage = "add";
            testAddAccount();
            std::puts("add ok");
            return 0;
        }
        if (only == "login") {
            stage = "login";
            testGameLogin();
            std::puts("login ok");
            return 0;
        }
        if (only == "store") {
            stage = "store";
            testStore();
            std::puts("store ok");
            return 0;
        }

        stage = "url";
        testUrl();
        stage = "createQr";
        testCreateQr();
        stage = "query";
        testQuery();
        stage = "exchange";
        testExchangeAndConfirm();
        stage = "store";
        testStore();
        stage = "login";
        testGameLogin();
        stage = "add";
        testAddAccount();
        stage = "mask";
        testMask();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL in %s (exception): %s\n", stage.c_str(), error.what());
        std::fflush(stderr);
        return 1;
    }

    std::puts("protocol_tests: OK");
    return 0;
}

