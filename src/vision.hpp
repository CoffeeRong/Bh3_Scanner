#pragma once
#include "qr_parser.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/wechat_qrcode.hpp>
#include <algorithm>
#include <cmath>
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
    // 与 payloads 一一对应的二维码外框（**原帧**坐标）。自动确认的窗口门控
    // （设计 D-10）需要它来判断二维码是否落在游戏窗口内；缩放/ROI 尝试的结果
    // 会先映射回原帧再记录，调用方拿到的始终是同一个坐标系。
    std::vector<cv::Rect> boxes;
};
// Inputs and decoded values can be sensitive. Do not log or persist either.
// Synchronous and deliberately bounded: full-size, optional reduced frame,
// then optional central ROI. Caller owns timing, cancellation and exceptions.
inline DecodeResult decodeAdaptiveWithPayloads(cv::wechat_qrcode::WeChatQRCode& detector,
                                               const cv::Mat& bgr, std::int64_t now) {
    DecodeResult result;
    if (bgr.empty()) return result;
    std::unordered_set<std::string> unique;
    // offset/scale：把本次尝试的坐标映射回原帧（roi 偏移 + 缩放比例）。
    auto tryImage = [&](const cv::Mat& image, double scale, cv::Point2i offset) {
        ++result.summary.attempts;
        try {
            std::vector<cv::Mat> points;
            // 返回 vector<cv::String>（不保证是 std::string 的别名），用 auto 接住。
            const auto values = detector.detectAndDecode(image, points);
            for (std::size_t i = 0; i < values.size(); ++i) {
                const std::string value(values[i]);
                if (value.empty() || !unique.insert(value).second) continue;
                ++result.summary.decoded;
                if (!scanner::parseQr(value, now)) continue;
                ++result.summary.valid;
                if (result.payloads.size() >= 4) continue;
                result.payloads.push_back(value);
                // 四边形 → 外接矩形 → 原帧坐标。points[i] 缺失时外框为空，
                // 门控侧按"位置未知"处理（不会误放行，见 qrInsideWindow）。
                cv::Rect box;
                if (i < points.size() && !points[i].empty()) {
                    box = cv::boundingRect(points[i]);
                    box.x = static_cast<int>(std::lround(box.x / scale)) + offset.x;
                    box.y = static_cast<int>(std::lround(box.y / scale)) + offset.y;
                    box.width = static_cast<int>(std::lround(box.width / scale));
                    box.height = static_cast<int>(std::lround(box.height / scale));
                }
                result.boxes.push_back(box);
            }
        } catch (const std::exception&) {
            return; // 检测器异常不致命：下一次尝试/下一帧继续
        }
    };
    tryImage(bgr, 1.0, {0, 0});
    if (result.summary.valid == 0 && std::max(bgr.cols, bgr.rows) > 1920) {
        const double scale = 1920.0 / std::max(bgr.cols, bgr.rows);
        cv::Mat reduced;
        cv::resize(bgr, reduced, cv::Size(), scale, scale, cv::INTER_AREA);
        tryImage(reduced, scale, {0, 0});
    }
    if (result.summary.valid == 0 && bgr.cols >= 320 && bgr.rows >= 240) {
        // Central ROI is an extra attempt, never a substitute for the full frame.
        const int width = bgr.cols * 3 / 5, height = bgr.rows * 3 / 5;
        const cv::Rect rect((bgr.cols - width) / 2, (bgr.rows - height) / 2, width, height);
        tryImage(bgr(rect), 1.0, {rect.x, rect.y});
    }
    return result;
}
inline DecodeSummary decodeAdaptive(cv::wechat_qrcode::WeChatQRCode& detector,
                                    const cv::Mat& bgr, std::int64_t now) {
    return decodeAdaptiveWithPayloads(detector, bgr, now).summary;
}
}
