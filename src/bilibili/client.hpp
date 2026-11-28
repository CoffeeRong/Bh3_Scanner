#pragma once
// B 服（Bilibili 渠道服）协议客户端：mihoyo combo SDK 端点的薄封装。
// 范围（drafts/DESIGN_V05.md §5.2）：E1 verify / E2 scan / E3 confirm / E4 dispatch / E5-E6 B 站登录。
// 纪律与 mihoyo::Client 一致：fail-closed、结构化错误、敏感缓冲发送后覆写、不落日志。
#include "mihoyo/client.hpp"
#include "net/http.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace scanner::bilibili {

// combo 侧设备占位：两个上游实现（MHY_Scanner / BBH3ScanLaunch）均使用全零常量，
// 服务器不校验设备一致性——按已验证形状实现（区别于官服链路的真实 device id）。
inline constexpr const char* kComboDevice = "0000000000000000";
// confirm payload 里 asterisk_name 的兜底值：游戏端会把它显示成登录来源的名字。
// 优先用账号昵称（与 MHY_Scanner 一致）；昵称缺失时才用这个常量。
inline constexpr const char* kAsteriskName = "崩坏3桌面扫码器用户";

struct ComboSession {
    std::string openId;
    std::string comboId;
    std::string comboToken; // 敏感：会话级凭据，仅内存使用、不落盘、不落日志（D-3）
};

// E5a：/api/client/rsa 的种子（PEM 公钥 + 明文前缀 hash）。
struct RsaSeed {
    std::string pemPublicKey;
    std::string hash;
};

// start_captcha 的种子（喂给 CaptchaServer 页面 URL）。
struct CaptchaSeed {
    std::string gt;
    std::string challenge;
    std::string gtUserId;
};

// 极验滑块完成后的答案（CaptchaServer::resultReady 给出 validate）。
struct CaptchaAnswer {
    std::string challenge;
    std::string gtUserId;
    std::string validate; // 敏感：一次有效
};

// E5b 登录结果：首次无验证码尝试返回 CaptchaRequired（携带种子），
// 带验证码答案的尝试返回 Credentials 或 Failure（不再循环）。
struct LoginOutcome {
    enum class Kind { Credentials, CaptchaRequired, Failure } kind = Kind::Failure;
    std::string uid;        // 敏感（Credentials 时）
    std::string accessKey;  // 敏感：长期凭据，DPAPI 落盘前的内存形态
    std::string message;    // Failure 时的中文可行动文案
    std::string gt;         // CaptchaRequired 时的极验种子
    std::string challenge;
    std::string gtUserId;
};

// 社区版本源（设计 §4.3 / D-4）里某个游戏版本对应的 dispatch 预取数据。
struct OaVersionEntry {
    std::string oaToken;
    std::string dispatch;
};
using OaVersionMap = std::map<std::string, OaVersionEntry>;

class Client {
public:
    explicit Client(net::Transport& transport) : transport_(transport) {}

    // 社区源 A：SRA 公开 API 的当前游戏版本（顶层 version，例 "9.2"）。
    // 时效最好、开启前预更新、公开仓库可审计（D-4 定案为主源）。
    mihoyo::Result<std::string> fetchSraGameVersion();

    // 社区源 B：BBH3ScanLaunch 的 version.json（git 版本化、双镜像）。
    // oa_versions 的键是游戏版本、值含 oa_token 与预取 dispatch。
    mihoyo::Result<OaVersionMap> fetchOaVersions();

    // E1：uid + access_key → combo 会话（open_id / combo_id / combo_token）。
    // 每次登录现场换取（D-3），access_key 是唯一长期凭据。
    mihoyo::Result<ComboSession> verify(std::string_view uid, std::string_view accessKey);

    // E2：标记已扫。端点与官服相同，但 **device 必须与 E3 confirm 一致**——服务器
    // 校验"确认的 device == 扫码的 device"，不一致报 -105（真机 2026-11-28 踩坑：
    // 复用官服 markScanned 用了本机 deviceId，与 confirm 的常量 device 冲突）。
    // 形状对齐 BBH3ScanLaunch 的 scanCheck：带 sign，app_id 为字符串。
    mihoyo::Status scan(std::string_view ticket);

    // E4：取 dispatch 原文（嵌进 confirm 的 ext；字符串化 JSON，客户端不解析内容）。
    mihoyo::Result<std::string> queryDispatch(std::string_view bhVer, std::string_view oaToken);

    // E3：确认渠道票（proto=Combo，channel_id=14）。dispatch 为 E4 返回的原文。
    // displayName 写进 payload.raw.asterisk_name——游戏端会把它显示成登录来源的
    // 名字（真机发现沿用常量会显示"崩坏3桌面扫码器用户"）；空则回退常量。
    // 必须带 sign（U2 结论：Python dict repr 形式的 payload 参与 HMAC）。
    mihoyo::Status confirm(std::string_view ticket, const ComboSession& session,
                           std::string_view dispatch, std::string_view displayName = {});

    // E5a：取 RSA 种子（密码加密用）。
    mihoyo::Result<RsaSeed> fetchRsaSeed();

    // E5 前置：取极验种子（gt / challenge / gt_user_id）。
    mihoyo::Result<CaptchaSeed> startCaptcha();

    // E5b：B 站账号密码登录。answer 为空时做首次尝试（需要验证码 → CaptchaRequired）；
    // 带答案时不再循环，失败即 Failure（错误文案透传服务器 message）。
    mihoyo::Result<LoginOutcome> login(std::string_view account, std::string_view password,
                                       const CaptchaAnswer& answer = {});

    // E6：B 站昵称（可选展示信息，失败返回空值不算致命）。
    std::optional<std::string> nickname(std::string_view uid, std::string_view accessKey);

private:
    net::Transport& transport_;
};

} // namespace scanner::bilibili
