// 传输层探活：对真实端点做无凭据请求，验证 TLS 协议下限、证书校验、HTTPS 强制
// 与安全开关（重定向/Cookie 禁用、吊销检查）按整改 §9.1 #3 生效。
// 手动诊断工具（BUILD_QR_DIAGNOSTIC），不进 ctest——它打真实网络。
// 不携带任何账号数据；请求目标为米哈游官方无鉴权端点与公开 TLS 测试服务。
#include "net/http.hpp"

#include <cstdio>
#include <iostream>
#include <string>

namespace {

int failures = 0;

void report(const std::string& name, bool ok, const std::string& detail) {
    std::cout << (ok ? "[通过] " : "[失败] ") << name << (detail.empty() ? "" : " —— " + detail)
              << "\n";
    if (!ok) ++failures;
}

scanner::net::Request getRequest(const std::string& url) {
    scanner::net::Request request;
    request.url = url;
    return request;
}

} // namespace

int main() {
    scanner::net::WinHttpTransport transport;
    std::cout << "TLS 协议集: " << transport.securityNote() << "\n";

    // 1. 官方无鉴权端点：TLS 握手 + 连接 + 响应（任何 HTTP 状态都算连通）。
    {
        const auto response =
            transport.send(getRequest("https://outer-dp-bb01.bh3.com/query_gameserver"
                                      "?version=1.0.0_gf_android_bilibili&t=1"));
        const bool ok = response.error.empty() && response.status != 0;
        report("HTTPS 官方端点连通（无凭据）", ok,
               response.error.empty() ? "HTTP " + std::to_string(response.status) + "，响应 " +
                                            std::to_string(response.body.size()) + " 字节"
                                      : response.error);
        // 请求成功 = 安全开关（重定向/Cookie/吊销）全部设置成功（设置失败会直接中止）。
    }

    // 2. 明文 HTTP 必须被拒绝（fail-closed 的最后一道闸）。
    {
        const auto response =
            transport.send(getRequest("http://outer-dp-bb01.bh3.com/query_gameserver"));
        report("明文 HTTP 请求被拒绝", !response.error.empty() &&
                                          response.error.find("HTTPS") != std::string::npos,
               response.error);
    }

    // 3. 坏证书必须被拒绝（公开 TLS 测试服务；网络不可达时按跳过计）。
    {
        const auto response = transport.send(getRequest("https://self-signed.badssl.com/"));
        if (response.error.empty()) {
            report("自签名证书被拒绝", false, "居然收到了响应——证书校验未生效！");
        } else if (response.error.find("12175") != std::string::npos) {
            // 12175 = ERROR_WINHTTP_SECURE_FAILURE：握手阶段被证书校验拒绝。
            report("自签名证书被拒绝", true, response.error);
        } else if (response.status == 0) {
            std::cout << "[跳过] 坏证书校验（测试服务不可达：" << response.error << "）\n";
        } else {
            report("自签名证书被拒绝", false, response.error);
        }
    }

    // 4. 会话超时参数与 1 MiB 响应上限为静态行为，此处不重复验证（见 ctest 与代码审查）。
    // 4. B 服登录关键端点：用假票据确认 WinHTTP 层可达（期望 retcode 非 0 但收到响应）。
    // 这条与"curl 能通"不同：curl 走 Schannel，不走 WinHTTP 的代理/吊销检查链路。
    {
        scanner::net::Request request;
        request.url = "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/scan";
        request.post = true;
        request.body = R"({"app_id":"1","device":"0000000000000000","ticket":"000000000000000000000000","ts":1})";
        request.headers = {{"Content-Type", "application/json"}};
        const auto response = transport.send(request);
        const bool reachable = response.error.empty() && response.status == 200 &&
                               response.body.find("retcode") != std::string::npos;
        report("api-sdk.mihoyo.com 可达（WinHTTP，假票据）", reachable,
               response.error.empty() ? "HTTP " + std::to_string(response.status) + "，" +
                                            response.body.substr(0, 80)
                                      : response.error);
    }

    if (failures == 0) {
        std::cout << "transport_live_check 全部通过\n";
        if (transport.revocationSkipped()) {
            std::cout << "注意：证书吊销状态不可查，已跳过吊销检查（证书链校验仍生效）。\n";
        }
        return 0;
    }
    std::cout << "transport_live_check 有 " << failures << " 项失败\n";
    return 1;
}
