#include "qr_image.hpp"

#include <QImage>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>

namespace app {
QPixmap renderQrPixmap(const std::string& text, int pixels, QString& error) {
    if (text.empty() || pixels < 64) {
        error = QStringLiteral("二维码内容或尺寸无效");
        return {};
    }
    try {
        cv::QRCodeEncoder::Params params;
        params.correction_level = cv::QRCodeEncoder::CORRECT_LEVEL_M;
        params.version = 0; // smallest version that fits
        const auto encoder = cv::QRCodeEncoder::create(params);
        cv::Mat code;
        encoder->encode(text, code);
        if (code.empty()) {
            error = QStringLiteral("二维码生成失败");
            return {};
        }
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
        const QImage image(scaled.data, scaled.cols, scaled.rows, static_cast<int>(scaled.step),
                           QImage::Format_Grayscale8);
        return QPixmap::fromImage(image.copy());
    } catch (const cv::Exception&) {
        error = QStringLiteral("二维码生成失败");
        return {};
    }
}
} // namespace app
