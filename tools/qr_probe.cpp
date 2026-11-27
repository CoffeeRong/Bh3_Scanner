// Diagnostic probe for the "add account" QR flow.
//
// Why this exists: the desktop app creates a login QR through the MiHoYo SDK and
// shows it to the user, who scans it with the miHoYo BBS (米游社) app. When the
// app rejects the code we cannot tell from inside Bh3_Scanner whether
//   1) the endpoint that created the ticket is wrong for 崩坏3,
//   2) the request headers (x-rpc-game_biz) put the ticket in the wrong bucket,
//   3) the ticket is fine and the phone rejected it for its own reasons.
// This tool tries several endpoint / header combinations, prints exactly what the
// server said, saves one PNG per combination, and then polls each ticket while the
// user scans the PNGs in order. The combination that reaches "Scanned" is the one
// the phone accepts.
//
// Everything it prints is also written to qr_probe_log.txt next to the images, so
// a console that closes on its own does not lose the evidence. It prints no ticket
// value (only the first four characters) and never logs a token.

#include <windows.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>

#include "json_extract.hpp"
#include "net/http.hpp"
#include "util/random.hpp"

namespace {

constexpr int kAppId = 1; // 崩坏3
constexpr int kPollSeconds = 40;
constexpr int kPollIntervalMs = 2000;

std::string g_log;

void logf(const char* format, ...) {
    char buffer[4096];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    std::fputs(buffer, stdout);
    std::fflush(stdout);
    g_log += buffer;
}

// std::filesystem returns std::u8string in C++20; everything else here is UTF-8 bytes.
std::string toUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

std::string exeDirectory() {
    wchar_t path[MAX_PATH * 4] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (length == 0) return {};
    return toUtf8(std::filesystem::path(path).parent_path());
}

long long findInt(const std::string& json, const std::string& key, long long fallback) {
    return qr_json::extractInt(json, key, fallback);
}

std::string findString(const std::string& json, const std::string& key) {
    // qr_json::extractString decodes \uXXXX (the server escapes '&' as "\u0026");
    // a naive backslash-skip corrupted the URL, which is exactly what made the
    // first generation of probe PNGs unreadable by the phone.
    return qr_json::extractString(json, key);
}

std::string maskUrl(std::string url) {
    const std::size_t pos = url.find("ticket=");
    if (pos == std::string::npos) return url;
    const std::size_t begin = pos + 7;
    std::size_t end = url.find('&', begin);
    if (end == std::string::npos) end = url.size();
    const std::string ticket = url.substr(begin, end - begin);
    const std::string shown = ticket.size() > 4 ? ticket.substr(0, 4) + "…" : "…";
    url.replace(begin, ticket.size(), shown);
    return url;
}

std::string ticketOf(const std::string& url) {
    const std::size_t pos = url.find("ticket=");
    if (pos == std::string::npos) return {};
    const std::size_t begin = pos + 7;
    std::size_t end = url.find('&', begin);
    if (end == std::string::npos) end = url.size();
    return url.substr(begin, end - begin);
}

scanner::net::Request makeRequest(const std::string& url, const std::string& device,
                                  const std::string& gameBiz, const std::string& body) {
    scanner::net::Request request;
    request.url = url;
    request.body = body;
    request.post = true;
    request.headers = {
        {"Accept", "application/json"},
        {"Content-Type", "application/json"},
        {"User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) miHoYoBBS/2.76.1"},
        {"x-rpc-app_id", "bll8iq97cem8"},
        {"x-rpc-app_version", "2.76.1"},
        {"x-rpc-client_type", "2"},
        {"x-rpc-device_id", device},
        {"x-rpc-game_biz", gameBiz},
        {"x-rpc-sdk_version", "2.16.0"},
    };
    return request;
}

bool saveQr(const std::string& text, const std::filesystem::path& path) {
    try {
        cv::QRCodeEncoder::Params params;
        params.correction_level = cv::QRCodeEncoder::CORRECT_LEVEL_M;
        cv::Mat code;
        cv::QRCodeEncoder::create(params)->encode(text, code);
        if (code.empty()) return false;
        cv::Mat padded;
        cv::copyMakeBorder(code, padded, 4, 4, 4, 4, cv::BORDER_CONSTANT, cv::Scalar(255));
        cv::Mat scaled;
        cv::resize(padded, scaled, cv::Size(480, 480), 0, 0, cv::INTER_NEAREST);
        return cv::imwrite(toUtf8(path), scaled);
    } catch (const cv::Exception&) {
        return false;
    }
}

struct Variant {
    const char* id;
    const char* fetchUrl;
    const char* queryUrl;
    const char* gameBiz;
    const char* note;
};

struct Result {
    std::string url;
    std::string ticket;
    std::string pngName;
    std::string lastStat;
};

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    std::filesystem::path outDir = exeDirectory();
    if (argc > 1 && argv[1] && argv[1][0]) outDir = std::filesystem::u8path(argv[1]);
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);

    const Variant variants[] = {
        {"A", "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/fetch",
         "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/query", "bbs_cn",
         "按游戏分区取码（与 scan/confirm 一致），game_biz=bbs_cn"},
        {"B", "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/fetch",
         "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/query", "bh3_cn",
         "按游戏分区取码，game_biz 也改成 bh3_cn"},
        {"C", "https://hk4e-sdk.mihoyo.com/hk4e_cn/combo/panda/qrcode/fetch",
         "https://hk4e-sdk.mihoyo.com/hk4e_cn/combo/panda/qrcode/query", "bbs_cn",
         "当前程序的做法（原神主机 + bbs_cn）"},
        {"D", "https://hk4e-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/fetch",
         "https://hk4e-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/query", "bh3_cn",
         "原神主机 + 崩坏3 分区"},
    };

    const std::string device = scanner::random::uuidV4();
    scanner::net::WinHttpTransport transport;

    logf("Bh3_Scanner qr_probe\n");
    logf("输出目录：%s\n", toUtf8(outDir).c_str());
    logf("device id：%s\n\n", device.c_str());
    logf("步骤 1：向四种组合各取一次登录二维码，看服务器怎么回答。\n\n");

    std::vector<Result> results(4);
    int usable = 0;
    for (int i = 0; i < 4; ++i) {
        const Variant& v = variants[i];
        const std::string body =
            std::string("{\"app_id\":") + std::to_string(kAppId) + ",\"device\":\"" + device + "\"}";
        const auto response = transport.send(makeRequest(v.fetchUrl, device, v.gameBiz, body));

        logf("[%s] %s\n      %s\n", v.id, v.note, v.fetchUrl);
        if (!response.error.empty()) {
            logf("      -> 网络失败：%s\n\n", response.error.c_str());
            continue;
        }
        const long long retcode = findInt(response.body, "retcode", -999999);
        const std::string message = findString(response.body, "message");
        logf("      -> HTTP %d, retcode=%lld, message=\"%s\"\n", response.status, retcode,
             message.c_str());
        if (!response.ok() || retcode != 0) {
            logf("      -> 该组合不可用。\n\n");
            continue;
        }
        const std::string url = findString(response.body, "url");
        if (url.empty()) {
            logf("      -> 没有返回 url。\n\n");
            continue;
        }
        Result& r = results[static_cast<std::size_t>(i)];
        r.url = url;
        r.ticket = ticketOf(url);
        r.pngName = std::string("qr_probe_") + v.id + ".png";
        logf("      -> url=%s\n", maskUrl(url).c_str());
        if (saveQr(url, outDir / r.pngName)) {
            logf("      -> 二维码已保存：%s\n\n", toUtf8(outDir / r.pngName).c_str());
            ++usable;
        } else {
            r.pngName.clear();
            logf("      -> 写 PNG 失败，仍可用上面的链接手工生成二维码。\n\n");
        }
    }

    if (usable == 0) {
        logf("四种组合都没有拿到二维码，说明是网络或接口整体不可用，先别扫。\n");
        logf("检查：能不能打开 https://api-sdk.mihoyo.com/ ；是否有代理/加速器在拦 HTTPS。\n");
    } else {
        // Cross-check: a ticket created on one host may be invisible to the other.
        // The phone resolves the code through the game's own bucket, so a ticket that
        // only exists under hk4e_cn would fail there while still working for us here.
        struct QueryHost {
            const char* label;
            const char* url;
        };
        const QueryHost hosts[] = {
            {"api-sdk/bh3_cn  ", "https://api-sdk.mihoyo.com/bh3_cn/combo/panda/qrcode/query"},
            {"hk4e-sdk/hk4e_cn", "https://hk4e-sdk.mihoyo.com/hk4e_cn/combo/panda/qrcode/query"},
        };
        logf("步骤 1.5：每张票据分别在两个分区各查一次（还没扫，正常应全是 Init）。\n\n");
        for (int i = 0; i < 4; ++i) {
            const Result& r = results[static_cast<std::size_t>(i)];
            if (r.url.empty()) continue;
            logf("[%s] ticket %.4s…\n", variants[i].id, r.ticket.c_str());
            for (const auto& h : hosts) {
                const std::string body = std::string("{\"app_id\":") + std::to_string(kAppId) +
                                         ",\"device\":\"" + device + "\",\"ticket\":\"" + r.ticket +
                                         "\"}";
                const auto response = transport.send(makeRequest(h.url, device, "bbs_cn", body));
                if (!response.error.empty()) {
                    logf("      %s -> 网络失败：%s\n", h.label, response.error.c_str());
                    continue;
                }
                logf("      %s -> HTTP %d retcode=%lld stat=%s message=\"%s\"\n", h.label,
                     response.status, findInt(response.body, "retcode", -999999),
                     findString(response.body, "stat").c_str(),
                     findString(response.body, "message").c_str());
            }
            logf("\n");
        }

        logf(
            "步骤 2：用手机米游社 App 依次扫描上面的 PNG，每张 %d 秒。\n"
            "        扫成功的那张会打印 Scanned / Confirmed；App 直接报错的会一直停在 Init。\n\n",
            kPollSeconds);

        for (int i = 0; i < 4; ++i) {
            Result& r = results[static_cast<std::size_t>(i)];
            if (r.url.empty()) continue;
            const Variant& v = variants[i];
            logf("[%s] 请现在扫描 %s（等待 %d 秒）…\n",
                 v.id, r.pngName.empty() ? "(PNG 未生成)" : r.pngName.c_str(), kPollSeconds);
            const std::string body = std::string("{\"app_id\":") + std::to_string(kAppId) +
                                     ",\"device\":\"" + device + "\",\"ticket\":\"" + r.ticket + "\"}";
            bool done = false;
            for (int elapsed = 0; elapsed < kPollSeconds && !done; elapsed += kPollIntervalMs / 1000) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kPollIntervalMs));
                const auto response = transport.send(makeRequest(v.queryUrl, device, v.gameBiz, body));
                if (!response.error.empty()) {
                    logf("      -> 轮询网络失败：%s\n", response.error.c_str());
                    continue;
                }
                const std::string stat = findString(response.body, "stat");
                const long long retcode = findInt(response.body, "retcode", -999999);
                const std::string message = findString(response.body, "message");
                if (stat != r.lastStat) {
                    logf("      %2ds: stat=%s retcode=%lld message=\"%s\"\n", elapsed, stat.c_str(),
                         retcode, message.c_str());
                    r.lastStat = stat;
                }
                if (stat == "Scanned") logf("      -> 手机已扫到，等待确认…\n");
                if (stat == "Confirmed") {
                    logf("      -> 手机已确认，这个组合可用！\n");
                    done = true;
                }
                if (stat == "Expired") {
                    logf("      -> 服务器已判定过期。\n");
                    done = true;
                }
            }
            if (!done) logf("      -> %d 秒内没有扫到（或服务器没认这个 ticket）。\n", kPollSeconds);
            logf("\n");
        }

        logf("小结：\n");
        for (int i = 0; i < 4; ++i) {
            const Result& r = results[static_cast<std::size_t>(i)];
            logf("  [%s] %-14s %s\n", variants[i].id,
                 r.url.empty() ? "无二维码" : r.lastStat.empty() ? "未扫描" : r.lastStat.c_str(),
                 variants[i].note);
        }
        logf(
            "\n请把以上全部输出贴回来（里面没有 token，ticket 只显示前 4 位）。\n"
            "如果四种组合都停在 Init，请另外告诉我：崩坏3 客户端自己显示的登录二维码，\n"
            "用同一个手机米游社 App 扫，能否成功。\n");
    }

    const auto logPath = outDir / "qr_probe_log.txt";
    std::ofstream file(logPath, std::ios::binary | std::ios::trunc);
    if (file) file.write(g_log.data(), static_cast<std::streamsize>(g_log.size()));

    logf("\n以上内容也写进了：%s\n", toUtf8(logPath).c_str());
    logf("按回车键关闭窗口…");
    std::fflush(stdout);
    std::getchar();
    return 0;
}
