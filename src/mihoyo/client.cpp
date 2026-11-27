#include "mihoyo/client.hpp"

#include "net/url.hpp"
#include "util/secret.hpp"
#include "util/text.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QString>

#include <utility>

namespace scanner::mihoyo {
namespace {
constexpr const char* kFetchUrl = "https://hk4e-sdk.mihoyo.com/hk4e_cn/combo/panda/qrcode/fetch";
constexpr const char* kQueryUrl = "https://hk4e-sdk.mihoyo.com/hk4e_cn/combo/panda/qrcode/query";
constexpr const char* kTakumiExchange =
    "https://api-takumi.mihoyo.com/account/ma-cn-session/app/getTokenByGameToken";
constexpr const char* kTakumiGameToken = "https://api-takumi.mihoyo.com/auth/api/getGameToken";
constexpr const char* kUserInfo = "https://bbs-api.miyoushe.com/user/api/getUserFullInfo";
constexpr const char* kPassportAppId = "dw9y09jqjpxc";
constexpr const char* kPassportCreateQr =
    "https://passport-api.mihoyo.com/account/ma-cn-passport/app/createQRLogin";
constexpr const char* kPassportQueryQr =
    "https://passport-api.mihoyo.com/account/ma-cn-passport/app/queryQRLoginStatus";
constexpr const char* kPassportScanQrLogin =
    "https://passport-api.mihoyo.com/account/ma-cn-passport/app/scanQRLogin";
constexpr const char* kPassportConfirmQrLogin =
    "https://passport-api.mihoyo.com/account/ma-cn-passport/app/confirmQRLogin";
// Shared "your cookie is no longer valid" code of the passport endpoints
// (observed with an invalid stoken, 2026-11-27).
constexpr int kLoginStateInvalid = -100;
constexpr const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) miHoYoBBS/2.76.1";
constexpr const char* kMobileUserAgent =
    "Mozilla/5.0 (Linux; Android 12; Unknow) AppleWebKit/537.36 (KHTML, like Gecko) "
    "miHoYoBBS/2.67.1";

ApiError error(ApiError::Kind kind, std::string message, int retcode = 0) {
    return ApiError{kind, retcode, std::move(message)};
}

std::string jsonText(const QJsonValue& value) {
    if (value.isString()) return value.toString().toStdString();
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (number >= 0 && number <= 9.0e15) {
            return QString::number(static_cast<qint64>(number)).toStdString();
        }
    }
    return {};
}

std::string compact(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}

struct Envelope {
    QJsonObject root;
    QJsonObject data;
    int retcode = -1;
    std::string message;
};

bool decode(const net::Response& response, Envelope& envelope, ApiError& failure) {
    if (!response.error.empty()) {
        failure = error(ApiError::Kind::Transport, response.error);
        return false;
    }
    if (response.status < 200 || response.status >= 300) {
        failure = error(ApiError::Kind::Http, "服务器返回 HTTP " + std::to_string(response.status));
        return false;
    }
    QJsonParseError parse{};
    const QJsonDocument document = QJsonDocument::fromJson(
        QByteArray::fromStdString(response.body), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        failure = error(ApiError::Kind::Protocol, "服务器响应格式异常");
        return false;
    }
    envelope.root = document.object();
    envelope.data = envelope.root.value("data").toObject();
    envelope.retcode = envelope.root.value("retcode").toInt(-1);
    envelope.message = text::sanitize(envelope.root.value("message").toString().toStdString());
    return true;
}

ApiError serverError(const Envelope& envelope) {
    std::string message = envelope.message;
    if (message.empty()) message = "请求被服务器拒绝";
    return error(ApiError::Kind::Server, std::move(message), envelope.retcode);
}

// -106 is the shared "ticket expired" code of the QR endpoints.
ApiError ticketError(const Envelope& envelope) {
    if (envelope.retcode == -106) {
        return error(ApiError::Kind::Expired, "二维码已过期", envelope.retcode);
    }
    return serverError(envelope);
}
} // namespace

const GameInfo& gameInfo(Game game) {
    static const GameInfo honkai3{1, "bh3_cn", "崩坏3"};
    static const GameInfo genshin{4, "hk4e_cn", "原神"};
    static const GameInfo starRail{8, "hkrpg_cn", "崩坏：星穹铁道"};
    static const GameInfo zenless{12, "nap_cn", "绝区零"};
    switch (game) {
        case Game::Honkai3: return honkai3;
        case Game::Genshin: return genshin;
        case Game::StarRail: return starRail;
        case Game::Zenless: return zenless;
    }
    return honkai3;
}

const char* channelName() { return "官服"; }

Client::Client(net::Transport& transport, std::string deviceId)
    : transport_(transport), deviceId_(std::move(deviceId)) {}

net::Request Client::build(std::string url, bool post, std::string body) const {
    net::Request request;
    request.url = std::move(url);
    request.post = post;
    request.body = std::move(body);
    request.headers = {
        {"Accept", "application/json"},
        {"User-Agent", kUserAgent},
        {"x-rpc-app_id", "bll8iq97cem8"},
        {"x-rpc-app_version", "2.76.1"},
        {"x-rpc-client_type", "2"},
        {"x-rpc-device_id", deviceId_},
        {"x-rpc-game_biz", "bbs_cn"},
        {"x-rpc-sdk_version", "2.16.0"},
    };
    return request;
}

Result<LoginQr> Client::createLoginQr(Game game) {
    const auto& info = gameInfo(game);
    const QJsonObject body{{"app_id", info.appId}, {"device", QString::fromStdString(deviceId_)}};
    net::Request request = build(kFetchUrl, true, compact(body));
    const net::Response response = transport_.send(request);
    secret::clear(request.body);

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) return Result<LoginQr>::failure(std::move(failure));
    if (envelope.retcode != 0) return Result<LoginQr>::failure(serverError(envelope));

    const std::string url = envelope.data.value("url").toString().toStdString();
    if (url.empty()) return Result<LoginQr>::failure(error(ApiError::Kind::Protocol, "服务器未返回二维码地址"));
    if (url.size() > 8192) return Result<LoginQr>::failure(error(ApiError::Kind::Protocol, "二维码地址异常"));

    const auto payload = parseQr(url, text::nowSeconds());
    if (!payload) {
        return Result<LoginQr>::failure(
            error(ApiError::Kind::Protocol, "二维码格式不受支持，可能接口已变更"));
    }
    if (payload->game != game) {
        return Result<LoginQr>::failure(error(ApiError::Kind::Protocol, "二维码所属游戏不匹配"));
    }
    return Result<LoginQr>::success(LoginQr{url, payload->ticket, payload->expiresAt});
}

Result<QrState> Client::queryLoginQr(Game game, std::string_view ticket) {
    const auto& info = gameInfo(game);
    const QJsonObject body{{"app_id", info.appId},
                           {"device", QString::fromStdString(deviceId_)},
                           {"ticket", QString::fromStdString(std::string(ticket))}};
    net::Request request = build(kQueryUrl, true, compact(body));
    const net::Response response = transport_.send(request);
    secret::clear(request.body);

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) return Result<QrState>::failure(std::move(failure));
    if (envelope.retcode == -106) {
        return Result<QrState>::failure(error(ApiError::Kind::Expired, "二维码已过期", envelope.retcode));
    }
    if (envelope.retcode != 0) return Result<QrState>::failure(serverError(envelope));

    const std::string stat = envelope.data.value("stat").toString().toStdString();
    QrState state;
    if (stat == "Init") {
        state.stat = QrStat::Init;
    } else if (stat == "Scanned") {
        state.stat = QrStat::Scanned;
    } else if (stat == "Confirmed") {
        state.stat = QrStat::Confirmed;
        const QJsonValue payload = envelope.data.value("payload");
        QJsonObject account;
        if (payload.isString()) {
            QJsonParseError parse{};
            const QJsonDocument document = QJsonDocument::fromJson(
                QByteArray::fromStdString(payload.toString().toStdString()), &parse);
            if (parse.error != QJsonParseError::NoError || !document.isObject()) {
                return Result<QrState>::failure(
                    error(ApiError::Kind::Protocol, "登录凭据解析失败"));
            }
            account = document.object();
        } else if (payload.isObject()) {
            // Upstream nests the account JSON in payload.raw as an escaped string.
            const QJsonObject wrapper = payload.toObject();
            const QJsonValue raw = wrapper.value("raw");
            if (raw.isString()) {
                QJsonParseError parse{};
                const QJsonDocument document = QJsonDocument::fromJson(
                    QByteArray::fromStdString(raw.toString().toStdString()), &parse);
                if (parse.error != QJsonParseError::NoError || !document.isObject()) {
                    return Result<QrState>::failure(
                        error(ApiError::Kind::Protocol, "登录凭据解析失败"));
                }
                account = document.object();
            } else {
                account = wrapper;
            }
        } else {
            return Result<QrState>::failure(error(ApiError::Kind::Protocol, "登录凭据缺失"));
        }
        state.uid = jsonText(account.value("uid"));
        state.gameToken = jsonText(account.value("token"));
        if (!text::isDigits(state.uid) || !text::isSafeToken(state.gameToken)) {
            secret::clear(state.gameToken);
            return Result<QrState>::failure(error(ApiError::Kind::Protocol, "登录凭据内容异常"));
        }
        return Result<QrState>::success(std::move(state));
    } else {
        state.stat = QrStat::Unknown;
    }
    return Result<QrState>::success(std::move(state));
}

net::Request Client::passportRequest(std::string url, std::string body) const {
    // The passport endpoints answer to the login-platform client, not the BBS
    // game-biz headers of build(); verified 2026-11-27 against the live API.
    net::Request request;
    request.url = std::move(url);
    request.post = true;
    request.body = std::move(body);
    request.headers = {
        {"Accept", "application/json"},
        {"Content-Type", "application/json"},
        {"User-Agent", kUserAgent},
        {"x-rpc-app_id", kPassportAppId},
        {"x-rpc-device_id", deviceId_},
    };
    return request;
}

Result<PassportQr> Client::createPassportQr() {
    net::Request request = passportRequest(kPassportCreateQr, {});
    const net::Response response = transport_.send(request);

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) return Result<PassportQr>::failure(std::move(failure));
    if (envelope.retcode != 0) return Result<PassportQr>::failure(serverError(envelope));

    PassportQr qr;
    qr.url = envelope.data.value("url").toString().toStdString();
    qr.ticket = envelope.data.value("ticket").toString().toStdString();
    if (qr.url.empty() || qr.url.size() > 8192 || qr.ticket.empty() || qr.ticket.size() > 128) {
        return Result<PassportQr>::failure(error(ApiError::Kind::Protocol, "服务器返回的登录二维码异常"));
    }
    return Result<PassportQr>::success(std::move(qr));
}

Result<PassportState> Client::queryPassportQr(std::string_view ticket) {
    const QJsonObject body{{"ticket", QString::fromStdString(std::string(ticket))}};
    net::Request request = passportRequest(kPassportQueryQr, compact(body));
    const net::Response response = transport_.send(request);
    secret::clear(request.body); // after send: clear() wipes the buffer

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) return Result<PassportState>::failure(std::move(failure));
    if (envelope.retcode != 0) {
        // Only the "ticket is dead" family rotates to a fresh code (-3501
        // observed for retired tickets). Anything else is a real server error:
        // surfacing it stops the flow instead of hammering createQRLogin into
        // a rate limit ("操作频繁请稍后重试").
        constexpr int kTicketDead = -3501;
        if (envelope.retcode == kTicketDead) {
            return Result<PassportState>::failure(
                error(ApiError::Kind::Expired,
                      envelope.message.empty() ? "二维码已失效" : envelope.message, envelope.retcode));
        }
        return Result<PassportState>::failure(serverError(envelope));
    }

    PassportState state;
    const std::string status = envelope.data.value("status").toString().toStdString();
    if (status == "Created") {
        state.stat = QrStat::Init;
        return Result<PassportState>::success(std::move(state));
    }
    if (status == "Scanned") {
        state.stat = QrStat::Scanned;
        return Result<PassportState>::success(std::move(state));
    }
    if (status != "Confirmed") {
        return Result<PassportState>::success(std::move(state));
    }
    state.stat = QrStat::Confirmed;
    const QJsonObject userInfo = envelope.data.value("user_info").toObject();
    state.uid = jsonText(userInfo.value("aid"));
    state.mid = jsonText(userInfo.value("mid"));
    // token_types=1 in the QR URL requests an stoken; take exactly that one and
    // fail closed when the server returns a different token set.
    const QJsonArray tokens = envelope.data.value("tokens").toArray();
    for (const auto& item : tokens) {
        const QJsonObject entry = item.toObject();
        if (entry.value("token_type").toInt() == 1) {
            state.stoken = jsonText(entry.value("token"));
            break;
        }
    }
    if (!text::isDigits(state.uid) || state.mid.empty() || !text::isSafeToken(state.stoken)) {
        secret::clear(state.stoken);
        return Result<PassportState>::failure(error(ApiError::Kind::Protocol, "账号凭据缺失或类型异常"));
    }
    return Result<PassportState>::success(std::move(state));
}

Result<Stoken> Client::exchangeGameToken(std::string_view uid, std::string_view gameToken) {    QJsonObject body;
    // account_id is numeric upstream; keep it numeric when it fits in 64 bits.
    const bool numeric = text::isDigits(uid) && uid.size() <= 18;
    if (numeric) {
        body.insert("account_id", QJsonValue(static_cast<qint64>(std::stoll(std::string(uid)))));
    } else {
        body.insert("account_id", QString::fromStdString(std::string(uid)));
    }
    body.insert("game_token", QString::fromStdString(std::string(gameToken)));
    net::Request request = build(kTakumiExchange, true, compact(body));
    request.headers.emplace_back("Referer", "https://app.mihoyo.com");
    request.headers.emplace_back("User-Agent", kMobileUserAgent);
    const net::Response response = transport_.send(request);
    secret::clear(request.body);

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) return Result<Stoken>::failure(std::move(failure));
    if (envelope.retcode != 0) return Result<Stoken>::failure(serverError(envelope));

    Stoken result;
    result.mid = jsonText(envelope.data.value("user_info").toObject().value("mid"));
    result.stoken = jsonText(envelope.data.value("token").toObject().value("token"));
    if (result.mid.empty() || !text::isSafeToken(result.stoken)) {
        secret::clear(result.stoken);
        return Result<Stoken>::failure(error(ApiError::Kind::Protocol, "账号凭据缺失或格式异常"));
    }
    return Result<Stoken>::success(std::move(result));
}

Result<std::string> Client::gameToken(std::string_view stoken, std::string_view mid) {
    const std::string url = std::string(kTakumiGameToken) + "?stoken=" +
                            net::percentEncode(stoken) + "&mid=" + net::percentEncode(mid);
    net::Request request = build(url, false, {});
    const net::Response response = transport_.send(request);

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) return Result<std::string>::failure(std::move(failure));
    if (envelope.retcode != 0) return Result<std::string>::failure(serverError(envelope));

    std::string token = jsonText(envelope.data.value("game_token"));
    if (!text::isSafeToken(token)) {
        secret::clear(token);
        return Result<std::string>::failure(error(ApiError::Kind::Protocol, "未取得游戏凭据"));
    }
    return Result<std::string>::success(std::move(token));
}

Result<std::string> Client::markScanned(Game game, std::string_view ticket) {
    const auto& info = gameInfo(game);
    const std::string url = std::string("https://api-sdk.mihoyo.com/") + info.bizKey +
                            "/combo/panda/qrcode/scan";
    const QJsonObject body{{"passport_app_id", kPassportAppId},
                           {"app_id", info.appId},
                           {"device", QString::fromStdString(deviceId_)},
                           {"ticket", QString::fromStdString(std::string(ticket))},
                           {"ts", static_cast<qint64>(text::nowSeconds())}};
    net::Request request = build(url, true, compact(body));
    const net::Response response = transport_.send(request);
    secret::clear(request.body);

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) return Result<std::string>::failure(std::move(failure));
    if (envelope.retcode != 0) return Result<std::string>::failure(ticketError(envelope));
    // The scan response carries the passport confirmation URL; without it the
    // official-account confirmation cannot proceed (verified live 2026-11-27).
    return Result<std::string>::success(
        envelope.data.value("passport_qr_url").toString().toStdString());
}

Status Client::confirmLogin(std::string_view passportQrUrl, std::string_view stoken,
                            std::string_view mid) {
    const auto parsed = net::parseUrl(passportQrUrl);
    const auto tk = parsed ? net::queryValue(parsed->query, "tk") : std::nullopt;
    const auto tokenTypes = parsed ? net::queryValue(parsed->query, "token_types") : std::nullopt;
    if (!tk || tk->empty() || tk->size() > 128) {
        return Status{error(ApiError::Kind::Protocol, "服务器未返回有效的确认地址")};
    }
    const std::string types = (tokenTypes && !tokenTypes->empty()) ? *tokenTypes : "1";

    // Upstream MHY_Scanner shape: the same body for both calls, authenticated by
    // the stoken cookie (no game_token, no qrcode/confirm). NOTE: these two
    // endpoints answer under the BBS client identity (bll8iq97cem8) — the
    // passport create/query endpoints above use dw9y09jqjpxc. Mixing them up
    // leaves the game QR stuck on "请在手机上点击确认登录" (observed 2026-11-27).
    const QJsonObject body{{"ticket", QString::fromStdString(*tk)},
                           {"token_types", QJsonArray{QString::fromStdString(types)}}};
    const std::string cookie = "stoken=" + std::string(stoken) + ";mid=" + std::string(mid);

    for (const char* endpoint : {kPassportScanQrLogin, kPassportConfirmQrLogin}) {
        net::Request request = passportRequest(endpoint, compact(body));
        // Override the passport client identity: the scan/confirm pair is BBS-scoped.
        for (auto& header : request.headers) {
            if (header.first == "x-rpc-app_id") header.second = "bll8iq97cem8";
        }
        request.headers.emplace_back("Cookie", cookie);
        const net::Response response = transport_.send(request);
        secret::clear(request.body);

        Envelope envelope;
        ApiError failure;
        if (!decode(response, envelope, failure)) return Status{std::move(failure)};
        if (envelope.retcode != 0) {
            if (envelope.retcode == kLoginStateInvalid) {
                return Status{error(ApiError::Kind::Server,
                                    "账号登录态已失效，请移除后重新添加该账号", envelope.retcode)};
            }
            return Status{ticketError(envelope)};
        }
    }
    return Status{};
}

std::optional<std::string> Client::nickname(std::string_view uid) {
    const std::string url =
        std::string(kUserInfo) + "?uid=" + net::percentEncode(uid);
    net::Request request = build(url, false, {});
    const net::Response response = transport_.send(request);

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure) || envelope.retcode != 0) return std::nullopt;
    const std::string name = text::sanitize(
        envelope.data.value("user_info").toObject().value("nickname").toString().toStdString(), 64);
    if (name.empty()) return std::nullopt;
    return name;
}
} // namespace scanner::mihoyo
