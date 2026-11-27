#pragma once
#include "qr_parser.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/wechat_qrcode.hpp>
#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>
namespace scanner::vision {
struct DecodeSummary { int decoded = 0; int valid = 0; int attempts = 0; };
struct DecodeResult {
    DecodeSummary summary;
    // Raw QR payload strings. They contain a login ticket: never log or persist
    // them, and parse them immediately so only a validated ticket is retained.
    std::vector<std::string> payloads;
};
// Inputs and decoded values can be sensitive. Do not log or persist either.
// Synchronous and deliberately bounded: full-size, optional reduced frame,
// then optional central ROI. Caller owns timing, cancellation and exceptions.
inline DecodeResult decodeAdaptiveWithPayloads(cv::wechat_qrcode::WeChatQRCode& detector,
                                               const cv::Mat& bgr, std::int64_t now) {
    DecodeResult result;
    if (bgr.empty()) return result;
    std::unordered_set<std::string> unique;
    auto tryImage = [&](const cv::Mat& image) {
        ++result.summary.attempts;
        const auto values = detector.detectAndDecode(image);
        for (const auto& value : values) {
            if (value.empty() || !unique.insert(value).second) continue;
            ++result.summary.decoded;
            if (scanner::parseQr(value, now)) {
                ++result.summary.valid;
                if (result.payloads.size() < 4) result.payloads.push_back(value);
            }
        }
    };
    tryImage(bgr);
    if (result.summary.valid == 0 && std::max(bgr.cols, bgr.rows) > 1920) {
        const double scale = 1920.0 / std::max(bgr.cols, bgr.rows);
        cv::Mat reduced;
        cv::resize(bgr, reduced, cv::Size(), scale, scale, cv::INTER_AREA);
        tryImage(reduced);
    }
    if (result.summary.valid == 0 && bgr.cols >= 320 && bgr.rows >= 240) {
        // Central ROI is an extra attempt, never a substitute for the full frame.
        const int width = bgr.cols * 3 / 5, height = bgr.rows * 3 / 5;
        const cv::Rect rect((bgr.cols - width) / 2, (bgr.rows - height) / 2, width, height);
        tryImage(bgr(rect));
    }
    return result;
}
inline DecodeSummary decodeAdaptive(cv::wechat_qrcode::WeChatQRCode& detector,
                                    const cv::Mat& bgr, std::int64_t now) {
    return decodeAdaptiveWithPayloads(detector, bgr, now).summary;
}
}
