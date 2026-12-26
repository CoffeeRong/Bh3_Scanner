// 极验回环服务测试：URL 形状、页面下发、/ret 单次回传（信号）、challenge 不一致拒绝、
// 超时失败。全部走 127.0.0.1 随机端口，不依赖外网（页面里 gt.js 的 CDN 引用只是字符串）。
#include "bilibili/captcha_server.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>

#include <cstdio>
#include <iostream>
#include <string>

namespace {

#define CHECK(x)                                                                          \
    do {                                                                                  \
        if (!(x)) {                                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

int portOf(const std::string& url) {
    const std::size_t pos = url.find("127.0.0.1:");
    CHECK(pos != std::string::npos);
    return std::stoi(url.substr(pos + 10));
}

std::string httpGet(const std::string& path) {
    return "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
}

std::string httpPostJson(const std::string& path, const std::string& payload) {
    return "POST " + path +
           " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: " +
           std::to_string(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload;
}

// 发请求并收完整响应（Connection: close 由服务端触发结束）。
std::string roundTrip(int port, const std::string& request) {
    QTcpSocket socket;
    QEventLoop loop;
    std::string body;
    QObject::connect(&socket, &QTcpSocket::connected, [&] { socket.write(request.data()); });
    QObject::connect(&socket, &QTcpSocket::readyRead,
                     [&] { body += socket.readAll(); });
    QObject::connect(&socket, &QTcpSocket::disconnected, [&] { loop.quit(); });
    QTimer::singleShot(3000, &loop, [&] { loop.quit(); });
    socket.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(port));
    loop.exec();
    return body;
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    scanner::bilibili::CaptchaServer server;
    QString gotChallenge, gotValidate;
    bool gotResult = false, gotFailure = false, gotCancelled = false;
    QObject::connect(&server, &scanner::bilibili::CaptchaServer::resultReady,
                     [&](const QString& challenge, const QString& validate) {
                         gotResult = true;
                         gotChallenge = challenge;
                         gotValidate = validate;
                     });
    QObject::connect(&server, &scanner::bilibili::CaptchaServer::failed,
                     [&](const QString&) { gotFailure = true; });
    QObject::connect(&server, &scanner::bilibili::CaptchaServer::cancelled,
                     [&] { gotCancelled = true; });

    // 1. 启动与 URL 形状。
    CHECK(server.start("gt-test", "challenge-test", "user-1"));
    const std::string url = server.url();
    CHECK(url.find("http://127.0.0.1:") == 0);
    CHECK(url.find("challenge=challenge-test") != std::string::npos);
    CHECK(url.find("gt=gt-test") != std::string::npos);
    CHECK(url.find("userid=user-1") != std::string::npos);
    const int port = portOf(url);

    // 2. GET 页面：含 initGeetest、固定版本 SDK 与 200 状态（形状对齐 MHY_Scanner）。
    {
        const std::string response = roundTrip(port, httpGet("/?captcha_type=1&challenge=challenge-test&gt=gt-test&userid=user-1&gs=1"));
        CHECK(response.find("200 OK") != std::string::npos);
        CHECK(response.find("initGeetest") != std::string::npos);
        CHECK(response.find("static/js/gt.0.5.2.js") != std::string::npos);
        CHECK(response.find("getValidate") != std::string::npos);
        CHECK(response.find("/ret") != std::string::npos); // 页面内回传目标
        CHECK(!gotResult && !gotFailure);
    }

    // 3. /ret 回传：challenge 一致 → 200 + resultReady 信号。
    server.start("gt-test", "challenge-test", "user-1");
    const int port2 = portOf(server.url());
    {
        const std::string payload =
            R"({"challenge":"challenge-test","validate":"val-1","seccode":"val-1|jordan"})";
        const std::string response = roundTrip(port2, httpPostJson("/ret", payload));
        CHECK(response.find("200 OK") != std::string::npos);
        CHECK(gotResult);
        CHECK(gotValidate == "val-1");
        CHECK(gotChallenge == "challenge-test");
        CHECK(!gotFailure);
    }

    // 3b. 用户点关闭（cancelled 上报）→ cancelled 信号，且不产生 resultReady。
    {
        gotResult = false;
        gotCancelled = false;
        CHECK(server.start("gt-test", "challenge-test", "user-1"));
        const auto stale = httpPostJson("/ret", R"({"challenge":"previous","cancelled":true})");
        CHECK(roundTrip(portOf(server.url()), stale).find("400 Bad Request") != std::string::npos);
        CHECK(!gotCancelled);
        const std::string payload = R"({"challenge":"challenge-test","cancelled":true})";
        const std::string response =
            roundTrip(portOf(server.url()), httpPostJson("/ret", payload));
        CHECK(response.find("200 OK") != std::string::npos);
        CHECK(gotCancelled);
        CHECK(!gotResult);
        CHECK(!gotFailure);
    }

    // 4. challenge 不一致 → 400 且不发信号。
    gotResult = false;
    CHECK(server.start("gt-test", "challenge-test", "user-1"));
    {
        const std::string payload =
            R"({"challenge":"wrong","validate":"val-2","seccode":"x"})";
        const std::string response =
            roundTrip(portOf(server.url()), httpPostJson("/ret", payload));
        CHECK(response.find("400 Bad Request") != std::string::npos);
        CHECK(!gotResult && !gotFailure);
    }

    // 5. 超时 → failed 信号。
    gotFailure = false;
    server.setTimeoutMs(80);
    CHECK(server.start("gt-test", "challenge-test", "user-1"));
    {
        QEventLoop loop;
        QObject::connect(&server, &scanner::bilibili::CaptchaServer::failed, &loop, &QEventLoop::quit);
        QTimer::singleShot(1000, &loop, [&] { loop.quit(); });
        loop.exec();
        CHECK(gotFailure && !gotResult);
    }

    // 6. 未知路径 → 404。
    server.setTimeoutMs(3000);
    CHECK(server.start("gt-test", "challenge-test", "user-1"));
    {
        const std::string response =
            roundTrip(portOf(server.url()), httpGet("/unknown"));
        CHECK(response.find("404 Not Found") != std::string::npos);
    }

    std::cout << "captcha_server_tests passed\n";
    return 0;
}
