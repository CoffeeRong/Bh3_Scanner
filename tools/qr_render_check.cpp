// End-to-end render check for the "add account" QR pipeline.
//
// Question it answers, without a phone: when Bh3_Scanner fetches a real login
// QR from the miHoYo SDK and renders it exactly like AddAccountDialog does
// (OpenCV QRCodeEncoder, correction level M, auto version, 4-module quiet
// zone, 248 px nearest-neighbour resize), do independent decoders read the
// pixels back into the exact same URL?
//
// It fetches one real ticket (no account data is sent), writes app248.png and
// probe480.png, then decodes each with cv::QRCodeDetector and the WeChat
// engine (ScanModel). Any mismatch or decode failure is a rendering bug;
// everything matching means the rendering is sound and a phone-side failure
// must be looked for elsewhere.
//
// No ticket is printed (only the first four characters), no token is involved.

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/wechat_qrcode.hpp>

#include "json_extract.hpp"
#include "net/http.hpp"
#include "util/random.hpp"

namespace {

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

std::string maskUrl(const std::string& url) {
    const std::size_t pos = url.find("ticket=");
    if (pos == std::string::npos) return url;
    const std::size_t begin = pos + 7;
    std::size_t end = url.find('&', begin);
    if (end == std::string::npos) end = url.size();
    const std::string ticket = url.substr(begin, end - begin);
    const std::string shown = ticket.size() > 4 ? ticket.substr(0, 4) + "…" : "…";
    return url.substr(0, begin) + shown + url.substr(end);
}

// Same header set as Client::build() in src/mihoyo/client.cpp (no Content-Type,
// same UA and x-rpc values) so the server sees exactly what the app sends.
scanner::net::Request makeFetch(const std::string& device) {
    scanner::net::Request request;
    request.url = "https://hk4e-sdk.mihoyo.com/hk4e_cn/combo/panda/qrcode/fetch";
    request.post = true;
    request.body = "{\"app_id\":1,\"device\":\"" + device + "\"}";
    request.headers = {
        {"Accept", "application/json"},
        {"User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) miHoYoBBS/2.76.1"},
        {"x-rpc-app_id", "bll8iq97cem8"},
        {"x-rpc-app_version", "2.76.1"},
        {"x-rpc-client_type", "2"},
        {"x-rpc-device_id", device},
        {"x-rpc-game_biz", "bbs_cn"},
        {"x-rpc-sdk_version", "2.16.0"},
    };
    return request;
}

// Identical to app::renderQrPixmap() in app/qr_image.cpp (minus the Qt wrapper).
bool renderAppStyle(const std::string& text, int pixels, const std::filesystem::path& path) {
    try {
        cv::QRCodeEncoder::Params params;
        params.correction_level = cv::QRCodeEncoder::CORRECT_LEVEL_M;
        params.version = 0; // smallest version that fits
        const auto encoder = cv::QRCodeEncoder::create(params);
        cv::Mat code;
        encoder->encode(text, code);
        if (code.empty()) return false;
        if (code.channels() != 1) cv::cvtColor(code, code, cv::COLOR_BGR2GRAY);
        if (code.depth() != CV_8U) {
            cv::Mat converted;
            code.convertTo(converted, CV_8U);
            code = converted;
        }
        // Four modules of quiet zone; without it many scanners refuse the code.
        cv::Mat padded;
        cv::copyMakeBorder(code, padded, 4, 4, 4, 4, cv::BORDER_CONSTANT, cv::Scalar(255));
        cv::Mat scaled;
        cv::resize(padded, scaled, cv::Size(pixels, pixels), 0, 0, cv::INTER_NEAREST);
        return cv::imwrite(toUtf8(path), scaled);
    } catch (const cv::Exception&) {
        return false;
    }
}

struct DecodeReport {
    std::string text;
    bool decoded = false;
    bool exact = false;
};

DecodeReport decodeOpenCv(const cv::Mat& image) {
    DecodeReport report;
    try {
        cv::QRCodeDetector detector;
        report.text = detector.detectAndDecode(image);
        report.decoded = !report.text.empty();
        report.exact = report.decoded;
    } catch (const cv::Exception&) {
    }
    return report;
}

std::string modelDir() {
    // POST_BUILD copies ScanModel next to the exe (same convention as qr_test).
    const std::filesystem::path candidate = std::filesystem::path(exeDirectory()) / "ScanModel";
    std::error_code ec;
    if (std::filesystem::exists(candidate / "detect.prototxt", ec)) return toUtf8(candidate);
    return {};
}

DecodeReport decodeWeChat(const cv::Mat& image, const std::string& dir) {
    DecodeReport report;
    try {
        cv::wechat_qrcode::WeChatQRCode engine =
            dir.empty() ? cv::wechat_qrcode::WeChatQRCode{}
                        : cv::wechat_qrcode::WeChatQRCode(dir + "/detect.prototxt",
                                                          dir + "/detect.caffemodel",
                                                          dir + "/sr.prototxt",
                                                          dir + "/sr.caffemodel");
        const auto results = engine.detectAndDecode(image);
        if (!results.empty()) {
            report.text = results.front();
            report.decoded = !report.text.empty();
            report.exact = report.decoded;
        }
    } catch (const cv::Exception& e) {
        report.text = std::string("wechat engine error: ") + e.what();
    }
    return report;
}

void printReport(const char* label, const DecodeReport& report, const std::string& url) {
    if (!report.decoded) {
        std::printf("      %-12s -> 未解出 (%s)\n", label, report.text.c_str());
        return;
    }
    if (report.text == url) {
        std::printf("      %-12s -> 与原 URL 完全一致 ✓\n", label);
    } else {
        std::printf("      %-12s -> 内容不一致!\n        got : %s\n", label,
                    maskUrl(report.text).c_str());
    }
}

} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);

    const std::filesystem::path outDir = exeDirectory();
    const std::string device = scanner::random::uuidV4();
    const std::string models = modelDir();

    std::printf("Bh3_Scanner qr_render_check\n输出目录：%s\n", toUtf8(outDir).c_str());

    scanner::net::WinHttpTransport transport;
    const auto response = transport.send(makeFetch(device));
    if (!response.error.empty()) {
        std::printf("网络失败：%s\n（本工具需要真实网络；在沙箱里跑只会得到这一行）\n", response.error.c_str());
        std::getchar();
        return 0;
    }
    if (response.status < 200 || response.status >= 300) {
        std::printf("HTTP %d\n", response.status);
        std::getchar();
        return 0;
    }
    const long long retcode = qr_json::extractInt(response.body, "retcode", -999999);
    std::printf("fetch: HTTP %d retcode=%lld message=\"%s\"\n", response.status, retcode,
                qr_json::extractString(response.body, "message").c_str());

    const std::string url = qr_json::extractString(response.body, "url");
    if (retcode != 0 || url.empty()) {
        std::printf("没有拿到 URL，无法继续。\n");
        std::getchar();
        return 0;
    }
    std::printf("url  : %s\n长度 : %zu 字节\n\n", maskUrl(url).c_str(), url.size());

    // The exact app rendering (AddAccountDialog uses 248 px) and the probe's 480 px.
    bool ok = renderAppStyle(url, 248, outDir / "app248.png");
    std::printf("app248.png  : %s\n", ok ? "已生成（与主程序渲染参数完全一致）" : "生成失败");
    ok = renderAppStyle(url, 480, outDir / "probe480.png");
    std::printf("probe480.png: %s\n", ok ? "已生成（探针的渲染参数）" : "生成失败");

    for (const char* name : {"app248.png", "probe480.png"}) {
        const cv::Mat image = cv::imread(toUtf8(outDir / name), cv::IMREAD_GRAYSCALE);
        if (image.empty()) {
            std::printf("\n%s: 读不回来\n", name);
            continue;
        }
        std::printf("\n%s (%dx%d) 解码回环：\n", name, image.cols, image.rows);
        printReport("OpenCV", decodeOpenCv(image), url);
        printReport("WeChat", decodeWeChat(image, models), url);
    }

    std::printf(
        "\n结论判读：\n"
        "  两张图都被解出且与原 URL 完全一致 -> 渲染管线没问题，\n"
        "    手机报「扫码失败」要去别处找原因（App/账号侧，或把 app248.png 直接扫一次验证）。\n"
        "  任一张解不出或内容不一致 -> 这就是根因，把输出贴回来。\n"
        "  ticket 只显示前 4 位，没有 token。\n");
    std::getchar();
    return 0;
}
