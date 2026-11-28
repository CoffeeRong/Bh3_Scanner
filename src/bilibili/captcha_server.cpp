#include "bilibili/captcha_server.hpp"

#include "net/url.hpp"

#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpSocket>

#include <functional>
#include <memory>
#include <utility>

namespace scanner::bilibili {
namespace {

// 验证页：URL 参数携带 gt/challenge/userid；SDK 与配置逐项对齐 MHY_Scanner
// WindowGeeTest（线上 B 服登录在用的形状）：固定版本 SDK gt.0.5.2.js、
// product:'bind'、onReady → verify()、onSuccess → getValidate()。
// 与上游的差异是回传通道：改为同源 POST 到本服务的 /ret（页面本身就从
// 127.0.0.1:<port> 加载，无需 CORS）。页面同时服务于内嵌 WebView2 与外部浏览器，
// 因此不出现"关闭本页面"之类只对浏览器成立的文案。
// challenge 是一次性的：用户取消后必须回到程序重新发起登录（拿新 challenge），
// 因此 onClose 只上报"已取消"，不尝试复用旧 challenge。
constexpr const char* kCaptchaPage = R"PAGE(<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>崩坏3扫码器 · 安全验证</title>
<style>
  body{background:#ffffff;color:#1f2937;font-family:system-ui,-apple-system,"Segoe UI",sans-serif;
       text-align:center;padding:28px 16px;margin:0}
  #status{font-size:15px;line-height:1.6;min-height:24px}
  #geetest-div{display:inline-block;margin-top:14px;text-align:left}
  .ok{color:#15803d}.err{color:#b91c1c}.muted{color:#6b7280;font-size:13px}
</style></head>
<body>
<div id="status">正在加载安全验证组件…</div>
<div id="geetest-div"></div>
<script src="https://static.geetest.com/static/js/gt.0.5.2.js"></script>
<script>
const q = new URLSearchParams(location.search);
const statusEl = document.getElementById('status');
let finished = false;   // 成功或取消之后忽略组件的再次触发
function done(ok, text) {
  statusEl.className = ok ? 'ok' : 'err';
  statusEl.textContent = text;
}
function post(payload) {
  return fetch('/ret', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify(payload)
  });
}
try {
  initGeetest({
    protocol: 'https://',
    gt: q.get('gt'),
    challenge: q.get('challenge'),
    new_captcha: true,
    product: 'bind',
    api_server: 'api.geetest.com'
  }, function (captchaObj) {
    statusEl.textContent = '';
    captchaObj.onReady(function () { captchaObj.verify(); });
    captchaObj.onError(function () {
      if (!finished) done(false, '验证组件加载失败，请回到程序重新发起登录');
    });
    // 用户点关闭（X）：上报取消，程序据此隐藏验证区并可重试。
    // 该回调并非所有 SDK 版本都提供，缺失时不能让整个组件初始化抛错。
    if (typeof captchaObj.onClose === 'function') {
      captchaObj.onClose(function () {
        if (finished) return;
        finished = true;
        post({challenge: q.get('challenge'), cancelled: true}).catch(function () {});
        done(false, '已取消验证，请回到程序重新发起登录');
        // 关闭后销毁组件并清空容器：否则 SDK 会留下占位 DOM（形如 <a href="javascript:;">），
        // 在页面底部显示成 "javascript;;" 之类的残留文本。
        try { if (typeof captchaObj.destroy === 'function') captchaObj.destroy(); } catch (e) {}
        const host = document.getElementById('geetest-div');
        if (host) host.innerHTML = '';
      });
    }
    captchaObj.onSuccess(function () {
      if (finished) return;
      const v = captchaObj.getValidate();
      if (!v) { done(false, '未取得验证结果，请重新发起登录'); return; }
      post({
        challenge: v.geetest_challenge,
        validate: v.geetest_validate,
        seccode: v.geetest_seccode
      }).then(function (r) {
        if (!r.ok) throw new Error('HTTP ' + r.status);
        finished = true;
        done(true, '验证已完成，请回到程序继续');
      }).catch(function (e) {
        if (!finished) done(false, '回传失败（' + e.message + '），请重新发起登录');
      });
    });
  });
} catch (e) { done(false, String(e)); }
</script></body></html>)PAGE";

constexpr const char* kHttpOk = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                                "Content-Length: %1\r\nConnection: close\r\n\r\n";
constexpr const char* kHttpPlain = "HTTP/1.1 %1\r\nContent-Type: text/plain\r\n"
                                   "Content-Length: %2\r\nConnection: close\r\n\r\n%3";

// 请求缓冲上限：验证页回传的 JSON 很小，超限直接断开（fail-closed）。
constexpr std::size_t kMaxRequestBytes = 64 * 1024;

} // namespace

CaptchaServer::CaptchaServer(QObject* parent) : QObject(parent) {
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &CaptchaServer::finishWithTimeout);
    connect(&server_, &QTcpServer::newConnection, this, &CaptchaServer::handleConnection);
}

CaptchaServer::~CaptchaServer() {
    server_.close();
}

bool CaptchaServer::start(const std::string& gt, const std::string& challenge,
                          const std::string& gtUserId) {
    reset();
    gt_ = gt;
    challenge_ = challenge;
    gtUserId_ = gtUserId;
    if (!server_.listen(QHostAddress::LocalHost, 0)) {
        emit failed(QStringLiteral("无法启动本地验证服务"));
        return false;
    }
    url_ = "http://127.0.0.1:" + std::to_string(server_.serverPort()) +
           "/?captcha_type=1&challenge=" + net::percentEncode(challenge_) +
           "&gt=" + net::percentEncode(gt_) + "&userid=" + net::percentEncode(gtUserId_) +
           "&gs=1";
    timer_.start(timeoutMs_);
    return true;
}

void CaptchaServer::stop() {
    reset();
}

void CaptchaServer::reset() {
    timer_.stop();
    server_.close();
    finished_ = false;
}

void CaptchaServer::finishWithTimeout() {
    if (finished_) return;
    finished_ = true;
    server_.close();
    emit failed(QStringLiteral("验证超时，请重试"));
}

void CaptchaServer::handleConnection() {
    if (finished_) {
        server_.close();
        return;
    }
    QTcpSocket* socket = server_.nextPendingConnection();
    if (!socket) return;
    socket->setParent(this);
    connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);

    // 每连接一个累积缓冲；HTTP 报文可能分片到达，收全前不处理。
    const auto buffer = std::make_shared<QByteArray>();
    const auto process = std::make_shared<std::function<void()>>();
    *process = [this, socket, buffer, process]() {
        if (finished_ || buffer->size() > kMaxRequestBytes) {
            socket->disconnectFromHost();
            return;
        }
        const int headerEnd = buffer->indexOf("\r\n\r\n");
        if (headerEnd < 0) return; // 头未收全，等下一个 readyRead
        const QByteArray head = buffer->left(headerEnd);
        const QByteArray rest = buffer->mid(headerEnd + 4);
        const QByteArray requestLine = head.left(head.indexOf("\r\n"));

        // 仅页面根路径（"/" 或 "/?…"）下发验证页；其余 GET 一律 404。
        const bool isPage =
            requestLine.startsWith("GET / ") || requestLine.startsWith("GET /?");
        if (isPage) {
            const QByteArray page(kCaptchaPage);
            QByteArray response =
                QByteArray(kHttpOk).replace("%1", QByteArray::number(page.size()));
            response += page;
            socket->write(response);
            socket->disconnectFromHost();
            return;
        }

        long expected = -1;
        if (requestLine.startsWith("POST /ret")) {
            const QByteArray lowered = head.toLower();
            const int lengthKey = lowered.indexOf("content-length:");
            if (lengthKey >= 0) {
                const int lineEnd = lowered.indexOf("\r\n", lengthKey);
                expected = lowered.mid(lengthKey + 15, lineEnd - lengthKey - 15)
                               .trimmed()
                               .toLong();
            }
        }
        if (expected < 0 || rest.size() < expected) {
            // 体未收全 → 等待；路径不支持 → 404。
            if (requestLine.startsWith("POST /ret")) return;
            socket->write(QByteArray(kHttpPlain)
                              .replace("%1", "404 Not Found")
                              .replace("%2", "0")
                              .replace("%3", ""));
            socket->disconnectFromHost();
            return;
        }
        if (expected > static_cast<long>(kMaxRequestBytes)) {
            socket->disconnectFromHost();
            return;
        }

        const QJsonObject payload =
            QJsonDocument::fromJson(rest.left(static_cast<int>(expected))).object();
        const QString validate = payload.value("validate").toString();
        const QString challenge = payload.value("challenge").toString();
        // 用户点关闭（X）：challenge 已作废，立即结束会话并通知调用方。
        if (payload.value("cancelled").toBool() && !finished_) {
            finished_ = true;
            timer_.stop();
            server_.close();
            socket->write(QByteArray(kHttpPlain)
                              .replace("%1", "200 OK")
                              .replace("%2", "2")
                              .replace("%3", "ok"));
            socket->disconnectFromHost();
            emit cancelled();
            return;
        }
        if (!validate.isEmpty() && challenge.toStdString() == challenge_) {
            finished_ = true;
            timer_.stop();
            server_.close();
            socket->write(QByteArray(kHttpPlain)
                              .replace("%1", "200 OK")
                              .replace("%2", "2")
                              .replace("%3", "ok"));
            socket->disconnectFromHost();
            emit resultReady(QString::fromStdString(challenge_), validate);
            return;
        }
        socket->write(QByteArray(kHttpPlain)
                          .replace("%1", "400 Bad Request")
                          .replace("%2", "0")
                          .replace("%3", ""));
        socket->disconnectFromHost();
    };
    connect(socket, &QTcpSocket::readyRead, this, [socket, buffer, process] {
        buffer->append(socket->readAll());
        if (*process) (*process)();
    });
    buffer->append(socket->readAll());
    if (*process) (*process)();
}

} // namespace scanner::bilibili
