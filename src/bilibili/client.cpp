#include "bilibili/client.hpp"

#include "bilibili/rsa.hpp"
#include "bilibili/sign.hpp"
#include "net/url.hpp"
#include "util/secret.hpp"
#include "util/text.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace scanner::bilibili {

// 错误模型与官服共用（mihoyo::Result/Status/ApiError），flow::mapApiError 无需区分来源。
using mihoyo::ApiError;
using mihoyo::Status;

namespace {

constexpr const char* kVerifyUrl =
    "https://api-sdk.mihoyo.com/bh3_cn/combo/granter/login/v2/login";
constexpr const char* kScanUrl =
    "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/scan";
constexpr const char* kConfirmUrl =
    "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/confirm";
constexpr const char* kDispatchUrl = "https://outer-dp-bb01.bh3.com/query_gameserver";
// dispatch 是服务器拓扑数据，正常为几 KB；超出视为形状异常（fail-closed）。
constexpr std::size_t kMaxDispatchBytes = 256 * 1024;

constexpr const char* kBiliBase = "https://line1-sdk-center-login-sh.biligame.net";
constexpr const char* kRsaUrl = "https://line1-sdk-center-login-sh.biligame.net/api/client/rsa";
constexpr const char* kLoginUrl =
    "https://line1-sdk-center-login-sh.biligame.net/api/client/login";
constexpr const char* kCaptchaUrl =
    "https://line1-sdk-center-login-sh.biligame.net/api/client/start_captcha";
constexpr const char* kUserInfoUrl =
    "https://line1-sdk-center-login-sh.biligame.net/api/client/user.info";
constexpr const char* kBiliUserAgent = "Mozilla/5.0 BSGameSDK";

// B 站 SDK 表单模板：字段顺序即上游 JSON 模板顺序（body 用插入序，签名用排序序）。
// 固定值为上游设备指纹模板（伪造常量，2022 年起公开且沿用至今）；timestamp/
// client_timestamp/uid/access_key/pwd/验证码字段在构造时替换。设计 §9 已声明其性质。
constexpr Field kRsaTemplate[] = {
    {"operators", "5"}, {"merchant_id", "590"}, {"isRoot", "0"},
    {"domain_switch_count", "0"}, {"sdk_type", "1"}, {"sdk_log_type", "1"},
    {"timestamp", ""}, {"support_abis", "x86,armeabi-v7a,armeabi"}, {"access_key", ""},
    {"sdk_ver", "3.4.2"}, {"oaid", ""}, {"dp", "1280*720"}, {"original_domain", ""},
    {"imei", ""}, {"version", "1"}, {"udid", "KREhESMUIhUjFnJKNko2TDQFYlZkB3cdeQ=="},
    {"apk_sign", "4502a02a00395dec05a4134ad593224d"}, {"platform_type", "3"},
    {"old_buvid", "XZA2FA4AC240F665E2F27F603ABF98C615C29"},
    {"android_id", "84567e2dda72d1d4"}, {"fingerprint", ""},
    {"mac", "08:00:27:53:DD:12"}, {"server_id", "378"},
    {"domain", "line1-sdk-center-login-sh.biligame.net"}, {"app_id", "180"},
    {"version_code", "510"}, {"net", "4"}, {"pf_ver", "12"},
    {"cur_buvid", "XZA2FA4AC240F665E2F27F603ABF98C615C29"}, {"c", "1"},
    {"brand", "Android"}, {"client_timestamp", ""}, {"channel_id", "1"}, {"uid", ""},
    {"game_id", "180"}, {"ver", "6.1.0"}, {"model", "MuMu"},
};

constexpr Field kLoginTemplate[] = {
    {"operators", "5"}, {"merchant_id", "590"}, {"isRoot", "0"},
    {"domain_switch_count", "0"}, {"sdk_type", "1"}, {"sdk_log_type", "1"},
    {"timestamp", ""}, {"support_abis", "x86,armeabi-v7a,armeabi"}, {"access_key", ""},
    {"sdk_ver", "3.4.2"}, {"oaid", ""}, {"dp", "1280*720"}, {"original_domain", ""},
    {"imei", "227656364311444"}, {"gt_user_id", ""}, {"seccode", ""}, {"version", "1"},
    {"udid", "KREhESMUIhUjFnJKNko2TDQFYlZkB3cdeQ=="},
    {"apk_sign", "4502a02a00395dec05a4134ad593224d"}, {"platform_type", "3"},
    {"old_buvid", "XZA2FA4AC240F665E2F27F603ABF98C615C29"},
    {"android_id", "84567e2dda72d1d4"}, {"fingerprint", ""}, {"validate", ""},
    {"mac", "08:00:27:53:DD:12"}, {"server_id", "378"},
    {"domain", "line1-sdk-center-login-sh.biligame.net"}, {"app_id", "180"}, {"pwd", ""},
    {"version_code", "510"}, {"net", "4"}, {"pf_ver", "12"},
    {"cur_buvid", "XZA2FA4AC240F665E2F27F603ABF98C615C29"}, {"c", "1"},
    {"brand", "Android"}, {"client_timestamp", ""}, {"channel_id", "1"}, {"uid", ""},
    {"captcha_type", "1"}, {"game_id", "180"}, {"challenge", ""}, {"user_id", ""},
    {"ver", "6.1.0"}, {"model", "MuMu"},
};

constexpr Field kCaptchaTemplate[] = {
    {"operators", "5"}, {"merchant_id", "590"}, {"isRoot", "0"},
    {"domain_switch_count", "0"}, {"sdk_type", "1"}, {"sdk_log_type", "1"},
    {"timestamp", ""}, {"support_abis", "x86,armeabi-v7a,armeabi"}, {"access_key", ""},
    {"sdk_ver", "3.4.2"}, {"oaid", ""}, {"dp", "1280*720"}, {"original_domain", ""},
    {"imei", "227656364311444"}, {"version", "1"},
    {"udid", "KREhESMUIhUjFnJKNko2TDQFYlZkB3cdeQ=="},
    {"apk_sign", "4502a02a00395dec05a4134ad593224d"}, {"platform_type", "3"},
    {"old_buvid", "XZA2FA4AC240F665E2F27F603ABF98C615C29"},
    {"android_id", "84567e2dda72d1d4"}, {"fingerprint", ""},
    {"mac", "08:00:27:53:DD:12"}, {"server_id", "378"},
    {"domain", "line1-sdk-center-login-sh.biligame.net"}, {"app_id", "180"},
    {"version_code", "510"}, {"net", "4"}, {"pf_ver", "12"},
    {"cur_buvid", "XZA2FA4AC240F665E2F27F603ABF98C615C29"}, {"c", "1"},
    {"brand", "Android"}, {"client_timestamp", ""}, {"channel_id", "1"}, {"uid", ""},
    {"game_id", "180"}, {"ver", "6.1.0"}, {"model", "MuMu"},
};

constexpr Field kUserInfoTemplate[] = {
    {"cur_buvid", "XZA2FA4AC240F665E2F27F603ABF98C615C29"}, {"client_timestamp", ""},
    {"sdk_type", "1"}, {"isRoot", "0"}, {"merchant_id", "590"}, {"dp", "1280*720"},
    {"mac", "08:00:27:53:DD:12"}, {"uid", ""},
    {"support_abis", "x86,armeabi-v7a,armeabi"},
    {"apk_sign", "4502a02a00395dec05a4134ad593224d"}, {"platform_type", "3"},
    {"old_buvid", "XZA2FA4AC240F665E2F27F603ABF98C615C29"}, {"operators", "5"},
    {"fingerprint", ""}, {"model", "MuMu"},
    {"udid", "XXA31CBAB6CBA63E432E087B58411A213BFB7"}, {"net", "5"},
    {"app_id", "180"}, {"brand", "Android"}, {"oaid", ""}, {"game_id", "180"},
    {"timestamp", ""}, {"ver", "6.1.0"}, {"c", "1"}, {"version_code", "510"},
    {"server_id", "378"}, {"version", "1"}, {"domain_switch_count", "0"},
    {"pf_ver", "12"}, {"access_key", ""},
    {"domain", "line1-sdk-center-login-sh.biligame.net"}, {"original_domain", ""},
    {"imei", ""}, {"sdk_log_type", "1"}, {"sdk_ver", "3.4.2"},
    {"android_id", "84567e2dda72d1d4"}, {"channel_id", "1"},
};

// 构造 B 站表单：模板顺序为 body 序（pwd 值 percent-encode，其余原样——上游行为），
// 签名用排序后的原值串联。overrides 按 key 首次匹配替换。
struct BiliForm {
    std::string body;
    std::string sign;
};

BiliForm buildBiliForm(std::span<const Field> templ,
                       const std::vector<std::pair<std::string, std::string>>& overrides) {
    std::vector<std::pair<std::string, std::string>> kv;
    kv.reserve(templ.size());
    for (const Field& field : templ) {
        kv.emplace_back(std::string(field.first), std::string(field.second));
        for (const auto& override : overrides) {
            if (override.first == kv.back().first) {
                kv.back().second = override.second;
                break;
            }
        }
    }
    std::vector<Field> views;
    views.reserve(kv.size());
    for (const auto& item : kv) views.push_back({item.first, item.second});
    BiliForm form;
    form.sign = biliFormSign(kBiliSalt, views);
    for (const auto& item : kv) {
        form.body += item.first;
        form.body += '=';
        form.body += item.first == "pwd" ? net::percentEncode(item.second) : item.second;
        form.body += '&';
    }
    form.body += "sign=" + form.sign;
    return form;
}

net::Request postBiliForm(std::string url, const BiliForm& form) {
    net::Request request;
    request.url = std::move(url);
    request.post = true;
    request.body = form.body;
    request.headers = {{"Content-Type", "application/x-www-form-urlencoded"},
                       {"User-Agent", kBiliUserAgent}};
    return request;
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
    QJsonObject data;
    int retcode = -1;
    std::string message;
};

bool decode(const net::Response& response, Envelope& envelope, ApiError& failure) {
    if (!response.error.empty()) {
        failure = ApiError{ApiError::Kind::Transport, 0, response.error};
        return false;
    }
    if (response.status < 200 || response.status >= 300) {
        failure =
            ApiError{ApiError::Kind::Http, 0, "服务器返回 HTTP " + std::to_string(response.status)};
        return false;
    }
    const QJsonDocument document =
        QJsonDocument::fromJson(QByteArray::fromStdString(response.body));
    if (!document.isObject()) {
        failure = ApiError{ApiError::Kind::Protocol, 0, "服务器响应格式异常"};
        return false;
    }
    envelope.data = document.object().value("data").toObject();
    envelope.retcode = document.object().value("retcode").toInt(-1);
    envelope.message = text::sanitize(document.object().value("message").toString().toStdString());
    return true;
}

ApiError serverError(const Envelope& envelope) {
    std::string message = envelope.message.empty() ? "请求被服务器拒绝" : envelope.message;
    return ApiError{ApiError::Kind::Server, envelope.retcode, std::move(message)};
}

// ticket 过期族（-106 与官服一致；渠道票错误码语义 M0 探活后复核，U5）。
ApiError comboError(const Envelope& envelope) {
    if (envelope.retcode == -106) {
        return ApiError{ApiError::Kind::Expired, envelope.retcode, "二维码已过期"};
    }
    return serverError(envelope);
}

net::Request jsonPost(std::string url, std::string body) {
    net::Request request;
    request.url = std::move(url);
    request.post = true;
    request.body = std::move(body);
    request.headers = {{"Content-Type", "application/json"}};
    return request;
}

} // namespace

mihoyo::Result<ComboSession> Client::verify(std::string_view uid, std::string_view accessKey) {
    if (!text::isDigits(uid) || uid.empty() || uid.size() > 18 || accessKey.empty() ||
        accessKey.size() > 128) {
        return mihoyo::Result<ComboSession>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "B 服账号凭据格式异常"});
    }

    // 内层 data 字符串：uid 数字形态（与两个上游一致），access_key 字符串。
    // 签名覆盖的正是这串字节——"签名什么就发送什么"，键序无关紧要。
    QJsonObject inner;
    inner.insert("uid", static_cast<qint64>(std::stoll(std::string(uid))));
    inner.insert("access_key", QString::fromStdString(std::string(accessKey)));
    const std::string innerData = compact(inner);

    const Field signedFields[] = {
        {"app_id", "1"},
        {"channel_id", "14"},
        {"data", innerData},
        {"device", kComboDevice},
    };
    const std::string sign = comboSign(kComboSalt, signedFields);

    QJsonObject body;
    body.insert("app_id", 1);
    body.insert("channel_id", 14);
    body.insert("data", QString::fromStdString(innerData));
    body.insert("device", kComboDevice);
    body.insert("sign", QString::fromStdString(sign));

    net::Request request = jsonPost(kVerifyUrl, compact(body));
    const net::Response response = transport_.send(request);
    secret::clear(request.body); // 含 access_key：发送后立刻覆写

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) {
        return mihoyo::Result<ComboSession>::failure(std::move(failure));
    }
    if (envelope.retcode != 0) {
        return mihoyo::Result<ComboSession>::failure(serverError(envelope));
    }

    ComboSession session;
    session.openId = jsonText(envelope.data.value("open_id"));
    session.comboId = jsonText(envelope.data.value("combo_id"));
    session.comboToken = jsonText(envelope.data.value("combo_token"));
    if (session.openId.empty() || session.comboId.empty() ||
        !text::isSafeToken(session.comboToken)) {
        secret::clear(session.comboToken);
        return mihoyo::Result<ComboSession>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "B 服会话凭据缺失或格式异常"});
    }
    return mihoyo::Result<ComboSession>::success(std::move(session));
}

mihoyo::Result<std::string> Client::fetchSraGameVersion() {
    // SRA 公开 API：免鉴权、无需密钥；静态 JSON 由社区维护（开启前预更新）。
    // 注意响应是**顶层字段**（{"version":"9.2","versionName":…}），没有米哈游风格的
    // retcode/data 包络——不能走 decode()（2026-11-28 真机踩坑：取到空值报"版本号异常"）。
    net::Request request;
    request.url = "https://starrailassistant.top/api/v1/activity/bh3.json";
    request.headers = {{"Accept", "application/json"}};
    const net::Response response = transport_.send(request);
    if (!response.error.empty()) {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Transport, 0, response.error});
    }
    if (response.status < 200 || response.status >= 300) {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Http, 0,
                     "服务器返回 HTTP " + std::to_string(response.status)});
    }
    const QJsonDocument document =
        QJsonDocument::fromJson(QByteArray::fromStdString(response.body));
    if (!document.isObject()) {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "版本数据不是 JSON 对象"});
    }
    const std::string version =
        document.object().value("version").toString().trimmed().toStdString();
    // 只接受 "数字.数字[.数字]" 形状，避免把异常内容带进 URL/日志。
    if (version.empty() || version.size() > 32 ||
        !std::all_of(version.begin(), version.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || c == '.';
        }) ||
        version.front() == '.' || version.back() == '.') {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "版本号响应异常"});
    }
    return mihoyo::Result<std::string>::success(version);
}

mihoyo::Result<OaVersionMap> Client::fetchOaVersions() {
    // 双镜像：GitHub raw 优先，失败再试 Gitee（国内可达性）。
    // 同样是顶层字段：{"app_info":…, "sources":…, "oa_versions":{"9.1.0":{…}}}。
    constexpr const char* kSources[] = {
        "https://raw.githubusercontent.com/LoveElysia1314/BBH3ScanLaunch/main/updates/version.json",
        "https://gitee.com/LoveElysia1314/BBH3ScanLaunch/raw/main/updates/version.json",
    };
    ApiError lastError{ApiError::Kind::Transport, 0, "版本数据获取失败"};
    for (const char* source : kSources) {
        net::Request request;
        request.url = source;
        request.headers = {{"Accept", "application/json"}};
        const net::Response response = transport_.send(request);
        if (!response.error.empty()) {
            lastError = ApiError{ApiError::Kind::Transport, 0, response.error};
            continue;
        }
        if (response.status < 200 || response.status >= 300) {
            lastError = ApiError{ApiError::Kind::Http, 0,
                                 "服务器返回 HTTP " + std::to_string(response.status)};
            continue;
        }
        const QJsonDocument document =
            QJsonDocument::fromJson(QByteArray::fromStdString(response.body));
        if (!document.isObject()) {
            lastError = ApiError{ApiError::Kind::Protocol, 0, "版本数据不是 JSON 对象"};
            continue;
        }
        const QJsonObject oaVersions = document.object().value("oa_versions").toObject();
        if (oaVersions.isEmpty()) {
            lastError = ApiError{ApiError::Kind::Protocol, 0, "版本数据缺少 oa_versions"};
            continue;
        }
        OaVersionMap map;
        for (auto it = oaVersions.begin(); it != oaVersions.end(); ++it) {
            const std::string key = it.key().toStdString();
            if (key.empty() || key.size() > 32) continue;
            const QJsonObject entry = it.value().toObject();
            OaVersionEntry value;
            value.oaToken = entry.value("oa_token").toString().toStdString();
            value.dispatch = entry.value("dispatch").toString().toStdString();
            if (value.oaToken.empty() && value.dispatch.empty()) continue;
            map.emplace(key, std::move(value));
        }
        if (map.empty()) {
            lastError = ApiError{ApiError::Kind::Protocol, 0, "版本数据内容为空"};
            continue;
        }
        return mihoyo::Result<OaVersionMap>::success(std::move(map));
    }
    return mihoyo::Result<OaVersionMap>::failure(std::move(lastError));
}

mihoyo::Result<std::string> Client::queryDispatch(std::string_view bhVer,
                                                  std::string_view oaToken) {
    if (bhVer.empty() || bhVer.size() > 32 || oaToken.empty() || oaToken.size() > 256) {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "B 服版本信息缺失或格式异常"});
    }
    net::Request request;
    request.url = std::string(kDispatchUrl) + "?version=" +
                  net::percentEncode(std::string(bhVer) + "_gf_android_bilibili") +
                  "&token=" + net::percentEncode(oaToken);
    const net::Response response = transport_.send(request);

    if (!response.error.empty()) {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Transport, 0, response.error});
    }
    if (response.status < 200 || response.status >= 300) {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Http, 0,
                     "服务器返回 HTTP " + std::to_string(response.status)});
    }
    if (response.body.empty() || response.body.size() > kMaxDispatchBytes) {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "B 服登录分发信息异常"});
    }
    return mihoyo::Result<std::string>::success(response.body);
}

mihoyo::Status Client::scan(std::string_view ticket) {
    if (ticket.empty() || ticket.size() > 128) {
        return Status{ApiError{ApiError::Kind::Protocol, 0, "二维码票据格式异常"}};
    }
    // device 用 combo 常量（与 confirm 一致），不用本机 deviceId——见头文件说明。
    const std::int64_t now = text::nowSeconds();
    const std::string ts = std::to_string(now);
    const std::string ticketText(ticket);
    const Field signedFields[] = {
        {"app_id", "1"},
        {"device", kComboDevice},
        {"ticket", ticketText},
        {"ts", ts},
    };
    const std::string sign = comboSign(kComboSalt, signedFields);

    QJsonObject body;
    body.insert("app_id", "1"); // 上游此端点用字符串形态
    body.insert("device", kComboDevice);
    body.insert("ticket", QString::fromStdString(ticketText));
    body.insert("ts", static_cast<qint64>(now));
    body.insert("sign", QString::fromStdString(sign));

    net::Request request = jsonPost(kScanUrl, compact(body));
    const net::Response response = transport_.send(request);
    secret::clear(request.body); // 含 ticket：发送后立刻覆写

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) {
        return Status{std::move(failure)};
    }
    if (envelope.retcode != 0) {
        ApiError error = comboError(envelope);
        error.message += "（服务器错误码 " + std::to_string(envelope.retcode) + "）";
        return Status{std::move(error)};
    }
    return Status{};
}

mihoyo::Status Client::confirm(std::string_view ticket, const ComboSession& session,
                               std::string_view dispatch, std::string_view displayName) {
    if (ticket.empty() || ticket.size() > 128 || session.openId.empty() ||
        session.comboId.empty() || session.comboToken.empty() || dispatch.empty()) {
        return Status{ApiError{ApiError::Kind::Protocol, 0, "B 服确认参数不完整"}};
    }
    // 游戏端会把 asterisk_name 显示成"登录来源"的名字，优先用账号昵称
    // （真机发现固定常量会显示成"崩坏3桌面扫码器用户"）。
    const std::string asteriskName =
        displayName.empty() ? std::string(kAsteriskName) : std::string(displayName);

    // payload.raw / payload.ext：内层对象的 compact JSON 作为字符串嵌入（四层嵌套，§2.4）。
    QJsonObject raw;
    raw.insert("heartbeat", false);
    raw.insert("open_id", QString::fromStdString(session.openId));
    raw.insert("device_id", kComboDevice);
    raw.insert("app_id", "1");
    raw.insert("channel_id", "14");
    raw.insert("combo_token", QString::fromStdString(session.comboToken));
    raw.insert("asterisk_name", QString::fromStdString(asteriskName));
    raw.insert("combo_id", QString::fromStdString(session.comboId));
    raw.insert("account_type", "2");

    QJsonObject extData;
    extData.insert("accountType", "2");
    extData.insert("accountID", QString::fromStdString(session.openId));
    extData.insert("accountToken", QString::fromStdString(session.comboToken));
    extData.insert("dispatch", QString::fromStdString(std::string(dispatch)));
    QJsonObject ext;
    ext.insert("data", extData);

    QJsonObject payload;
    payload.insert("proto", "Combo");
    payload.insert("raw", QString::fromStdString(compact(raw)));
    payload.insert("ext", QString::fromStdString(compact(ext)));

    const std::int64_t now = text::nowSeconds();
    const std::string ts = std::to_string(now);
    // sign（U2 修正，2026-11-28 真机）：BBH3ScanLaunch（最新维护的 Python 实现）的
    // confirm 带 sign，MHY_Scanner 不带。探活"无 sign 返回 -106"只能证明票校验先行，
    // 不能证明签名可选——真机 confirm 被拒（"请求失败，请返回重试"）后按前者补齐。
    // 签名输入的形状：字段按 key 排序、k=v 以 & 连接、去掉末尾 &、全局去空格；
    // 对象值用 **Python dict repr**（单引号、紧凑内容）而非 JSON——上游 makeSign 是
    // f"{key}={data[key]}"，Python 对 dict 的 str() 就是这个形式。
    const std::string rawJson = compact(raw);
    const std::string extJson = compact(ext);
    const std::string payloadRepr = "{'raw':'" + rawJson + "','proto':'Combo','ext':'" +
                                    extJson + "'}";
    // 注意：Field.second 是 string_view，所有值必须在签名字段数组之前就活下来。
    // 写成 {"ticket", std::string(ticket)} 会让 string_view 指向一个已销毁的临时对象，
    // 签名读到垃圾值（2026-11-28 真机 confirm 被拒的根因）。
    const std::string ticketText(ticket);
    const Field signedFields[] = {
        {"app_id", "1"},
        {"device", kComboDevice},
        {"payload", payloadRepr},
        {"ticket", ticketText},
        {"ts", ts},
    };
    const std::string sign = comboSign(kComboSalt, signedFields);

    QJsonObject body;
    body.insert("device", kComboDevice);
    body.insert("app_id", 1);
    body.insert("ts", static_cast<qint64>(now)); // 数字形态；签名里用其十进制字符串
    body.insert("ticket", QString::fromStdString(std::string(ticket)));
    body.insert("payload", payload);
    body.insert("sign", QString::fromStdString(sign));

    net::Request request = jsonPost(kConfirmUrl, compact(body));
    const net::Response response = transport_.send(request);
    secret::clear(request.body); // 含 combo_token：发送后立刻覆写

    Envelope envelope;
    ApiError failure;
    if (!decode(response, envelope, failure)) {
        return Status{std::move(failure)};
    }
    if (envelope.retcode != 0) {
        // 附上 retcode：服务器文案（如"请求失败，请返回重试"）过于笼统，
        // 没有错误码无法判断是票、签名还是 dispatch 的问题。
        ApiError error = comboError(envelope);
        error.message += "（服务器错误码 " + std::to_string(envelope.retcode) + "）";
        return Status{std::move(error)};
    }
    return Status{};
}

// —— E5/E6：B 站 SDK 表单端点（响应为顶层 JSON 的 code 字段，无 retcode 包络）——

bool decodeBili(const net::Response& response, QJsonObject& root, ApiError& failure) {
    if (!response.error.empty()) {
        failure = ApiError{ApiError::Kind::Transport, 0, response.error};
        return false;
    }
    if (response.status < 200 || response.status >= 300) {
        failure = ApiError{ApiError::Kind::Http, 0,
                           "服务器返回 HTTP " + std::to_string(response.status)};
        return false;
    }
    const QJsonDocument document =
        QJsonDocument::fromJson(QByteArray::fromStdString(response.body));
    if (!document.isObject()) {
        failure = ApiError{ApiError::Kind::Protocol, 0, "服务器响应格式异常"};
        return false;
    }
    root = document.object();
    return true;
}

mihoyo::Result<RsaSeed> Client::fetchRsaSeed() {
    const std::string now = std::to_string(text::nowSeconds());
    const BiliForm form =
        buildBiliForm(kRsaTemplate, {{"timestamp", now}, {"client_timestamp", now}});
    const net::Response response = transport_.send(postBiliForm(kRsaUrl, form));

    QJsonObject root;
    ApiError failure;
    if (!decodeBili(response, root, failure)) {
        return mihoyo::Result<RsaSeed>::failure(std::move(failure));
    }
    RsaSeed seed;
    seed.pemPublicKey = root.value("rsa_key").toString().toStdString();
    seed.hash = root.value("hash").toString().toStdString();
    if (seed.pemPublicKey.find("-----BEGIN") == std::string::npos ||
        seed.pemPublicKey.size() > 8192 || seed.hash.empty() || seed.hash.size() > 128) {
        return mihoyo::Result<RsaSeed>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "B 站登录公钥响应异常"});
    }
    return mihoyo::Result<RsaSeed>::success(std::move(seed));
}

mihoyo::Result<CaptchaSeed> Client::startCaptcha() {
    const std::string now = std::to_string(text::nowSeconds());
    const BiliForm form =
        buildBiliForm(kCaptchaTemplate, {{"timestamp", now}, {"client_timestamp", now}});
    const net::Response response = transport_.send(postBiliForm(kCaptchaUrl, form));

    QJsonObject root;
    ApiError failure;
    if (!decodeBili(response, root, failure)) {
        return mihoyo::Result<CaptchaSeed>::failure(std::move(failure));
    }
    CaptchaSeed seed;
    seed.gt = root.value("gt").toString().toStdString();
    seed.challenge = root.value("challenge").toString().toStdString();
    seed.gtUserId = root.value("gt_user_id").toString().toStdString();
    if (seed.gt.empty() || seed.challenge.empty() || seed.gtUserId.empty() ||
        seed.gt.size() > 256 || seed.challenge.size() > 256 || seed.gtUserId.size() > 256) {
        return mihoyo::Result<CaptchaSeed>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "安全验证种子响应异常"});
    }
    return mihoyo::Result<CaptchaSeed>::success(std::move(seed));
}

mihoyo::Result<LoginOutcome> Client::login(std::string_view account, std::string_view password,
                                           const CaptchaAnswer& answer) {
    if (account.empty() || account.size() > 64 || password.empty() || password.size() > 64) {
        return mihoyo::Result<LoginOutcome>::failure(
            ApiError{ApiError::Kind::Protocol, 0, "账号或密码格式异常"});
    }
    const auto rsaSeed = fetchRsaSeed();
    if (!rsaSeed.ok()) {
        return mihoyo::Result<LoginOutcome>::failure(std::move(rsaSeed.error));
    }
    const auto cipher =
        rsaEncryptBase64(rsaSeed.value.hash + std::string(password), rsaSeed.value.pemPublicKey);
    if (!cipher.ok()) {
        return mihoyo::Result<LoginOutcome>::failure(
            ApiError{ApiError::Kind::Protocol, 0, cipher.error});
    }

    const std::string now = std::to_string(text::nowSeconds());
    std::vector<std::pair<std::string, std::string>> overrides = {
        {"timestamp", now},
        {"client_timestamp", now},
        {"user_id", std::string(account)},
        {"pwd", cipher.base64},
    };
    if (!answer.validate.empty()) {
        overrides.push_back({"gt_user_id", answer.gtUserId});
        overrides.push_back({"challenge", answer.challenge});
        overrides.push_back({"validate", answer.validate});
        overrides.push_back({"seccode", answer.validate + "|jordan"}); // B 站 SDK 约定后缀
    }

    const BiliForm form = buildBiliForm(kLoginTemplate, overrides);
    net::Request request = postBiliForm(kLoginUrl, form);
    const net::Response response = transport_.send(request);
    secret::clear(request.body); // 含密码密文：发送后立刻覆写

    QJsonObject root;
    ApiError failure;
    if (!decodeBili(response, root, failure)) {
        return mihoyo::Result<LoginOutcome>::failure(std::move(failure));
    }
    LoginOutcome outcome;
    outcome.uid = jsonText(root.value("uid"));
    outcome.accessKey = jsonText(root.value("access_key"));
    outcome.message = text::sanitize(root.value("message").toString().toStdString(), 200);
    if (!outcome.accessKey.empty() && text::isDigits(outcome.uid)) {
        outcome.kind = LoginOutcome::Kind::Credentials;
        return mihoyo::Result<LoginOutcome>::success(std::move(outcome));
    }
    if (answer.validate.empty()) {
        const auto captchaSeed = startCaptcha();
        if (!captchaSeed.ok()) {
            return mihoyo::Result<LoginOutcome>::failure(std::move(captchaSeed.error));
        }
        outcome.kind = LoginOutcome::Kind::CaptchaRequired;
        outcome.uid.clear();
        outcome.accessKey.clear();
        outcome.message.clear();
        outcome.gt = captchaSeed.value.gt;
        outcome.challenge = captchaSeed.value.challenge;
        outcome.gtUserId = captchaSeed.value.gtUserId;
        return mihoyo::Result<LoginOutcome>::success(std::move(outcome));
    }
    if (outcome.message.empty()) outcome.message = "登录失败";
    outcome.kind = LoginOutcome::Kind::Failure;
    return mihoyo::Result<LoginOutcome>::success(std::move(outcome));
}

std::optional<std::string> Client::nickname(std::string_view uid, std::string_view accessKey) {
    if (!text::isDigits(uid) || accessKey.empty() || accessKey.size() > 128) {
        return std::nullopt;
    }
    const std::string now = std::to_string(text::nowSeconds());
    const BiliForm form = buildBiliForm(kUserInfoTemplate,
                                        {{"timestamp", now},
                                         {"client_timestamp", now},
                                         {"uid", std::string(uid)},
                                         {"access_key", std::string(accessKey)}});
    net::Request request = postBiliForm(kUserInfoUrl, form);
    const net::Response response = transport_.send(request);
    secret::clear(request.body); // 含 access_key：发送后立刻覆写

    QJsonObject root;
    ApiError failure;
    if (!decodeBili(response, root, failure)) {
        return std::nullopt;
    }
    if (root.value("code").toInt(-1) != 0) return std::nullopt;
    const std::string uname =
        text::sanitize(root.value("uname").toString().toStdString(), 64);
    if (uname.empty()) return std::nullopt;
    return uname;
}

} // namespace scanner::bilibili
