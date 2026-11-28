// Live check for the passport QRLogin protocol, using the exact request path of
// the desktop app (WinHttpTransport + the same headers Client::passportRequest
// builds). Prints the raw server reply for create and six 1.5 s-apart queries
// so any non-zero retcode is visible before the app classifies it.
//
// Two sections:
//   A. raw requests  - shows the server's verbatim retcode/message/status
//   B. client layer  - what Client::createPassportQr / queryPassportQr make of it
//
// No account data is involved; the ticket is masked. Ends with a pause so a
// double-clicked window keeps its output.

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "mihoyo/client.hpp"
#include "net/http.hpp"
#include "net/url.hpp"
#include "util/random.hpp"

namespace {

constexpr const char* kCreate = "https://passport-api.mihoyo.com/account/ma-cn-passport/app/createQRLogin";
constexpr const char* kQuery = "https://passport-api.mihoyo.com/account/ma-cn-passport/app/queryQRLoginStatus";

std::string maskTicket(const std::string& ticket) {
    return ticket.size() > 8 ? ticket.substr(0, 8) + "…" : ticket;
}

// 响应体字段级打码（整改 §9.1 #8）：把 "ticket":"…"/"token":"…" 这类值截断成
// 前 4 个字符，其余敏感键整体隐藏。只保留结构与长度，足以判断协议形状。
std::string redactBody(const std::string& body) {
    static constexpr const char* kKeys[] = {"ticket", "token", "stoken", "mid", "aid",
                                            "uid",    "access_key", "refresh_token"};
    std::string out = body;
    for (const char* key : kKeys) {
        const std::string needle = std::string("\"") + key + "\":\"";
        std::size_t pos = 0;
        while ((pos = out.find(needle, pos)) != std::string::npos) {
            const std::size_t valueBegin = pos + needle.size();
            const std::size_t valueEnd = out.find('"', valueBegin);
            if (valueEnd == std::string::npos) break;
            const std::size_t length = valueEnd - valueBegin;
            const std::string masked =
                length > 4 ? out.substr(valueBegin, 4) + "…(共" + std::to_string(length) + "位)"
                           : "…";
            out.replace(valueBegin, length, masked);
            pos = valueBegin + masked.size();
        }
    }
    // 只打印前 400 字符：与旧行为保持一致，避免刷屏。
    return out.substr(0, 400);
}

scanner::net::Request passportRequest(const std::string& url, const std::string& body,
                                      const std::string& device) {
    scanner::net::Request request;
    request.url = url;
    request.post = true;
    request.body = body;
    request.headers = {
        {"Accept", "application/json"},
        {"Content-Type", "application/json"},
        {"User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) miHoYoBBS/2.76.1"},
        {"x-rpc-app_id", "dw9y09jqjpxc"},
        {"x-rpc-device_id", device},
    };
    return request;
}

} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
    const std::string device = scanner::random::uuidV4();
    scanner::net::WinHttpTransport transport;
    scanner::mihoyo::Client client(transport, device);

    std::printf("Bh3_Scanner passport_live_check\ndevice: %s\n\n", device.c_str());

    std::printf("== A. 原始请求 ==\n");
    const auto created = transport.send(passportRequest(kCreate, {}, device));
    // 整改 §9.1 #8：响应体含完整 ticket（确认后还含 stoken），必须字段级打码
    // 才能打印——这个工具的输出常被贴到聊天里求助。
    std::printf("create HTTP %d\n  body: %s\n\n", created.status,
                redactBody(created.body).c_str());

    std::string ticket;
    {
        // extract "ticket":"..." with a small scan (this tool avoids Qt)
        const std::string needle = "\"ticket\":\"";
        const auto pos = created.body.find(needle);
        if (pos != std::string::npos) {
            for (std::size_t i = pos + needle.size();
                 i < created.body.size() && created.body[i] != '"'; ++i) {
                ticket.push_back(created.body[i]);
            }
        }
    }
    if (ticket.empty()) {
        std::printf("没有拿到 ticket，终止。\n");
        std::getchar();
        return 0;
    }
    std::printf("ticket: %s\n\n", maskTicket(ticket).c_str());

    for (int i = 1; i <= 6; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        const auto response = transport.send(
            passportRequest(kQuery, "{\"ticket\":\"" + ticket + "\"}", device));
        std::printf("query #%d (t=%.1fs) HTTP %d\n  body: %s\n\n", i,
                    i * 1.5, response.status, redactBody(response.body).c_str());
    }

    std::printf("== B. Client 封装层判定 ==\n");
    auto qr = client.createPassportQr();
    if (!qr.ok()) {
        std::printf("createPassportQr -> error kind=%d message=\"%s\"\n",
                    static_cast<int>(qr.error.kind), qr.error.message.c_str());
    } else {
        std::printf("createPassportQr -> ok ticket=%s\n", maskTicket(qr.value.ticket).c_str());
        for (int i = 1; i <= 3; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            auto state = client.queryPassportQr(qr.value.ticket);
            if (state.ok()) {
                std::printf("queryPassportQr #%d -> ok stat=%d\n", i, static_cast<int>(state.value.stat));
            } else {
                std::printf("queryPassportQr #%d -> error kind=%d retcode=%d message=\"%s\"\n", i,
                            static_cast<int>(state.error.kind), state.error.retcode,
                            state.error.message.c_str());
            }
        }
    }

    std::printf("\n把以上全部输出贴回来（ticket 已打码）。\n按回车键关闭窗口…");
    std::fflush(stdout);
    std::getchar();
    return 0;
}
