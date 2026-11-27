#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/wechat_qrcode.hpp>
#include "vision.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
namespace fs = std::filesystem;
static fs::path executableDir() {
    std::vector<wchar_t> buf(32768);
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (!n || n >= buf.size()) throw std::runtime_error("Cannot locate test");
    return fs::path(std::wstring(buf.data(), n)).parent_path();
}
static cv::Mat readImage(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open test image");
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return cv::imdecode(bytes, cv::IMREAD_COLOR);
}
int wmain() {
    try {
        const auto dir = executableDir();
        const auto models = dir / L"ScanModel";
        cv::wechat_qrcode::WeChatQRCode detector(
            (models / L"detect.prototxt").string(), (models / L"detect.caffemodel").string(),
            (models / L"sr.prototxt").string(), (models / L"sr.caffemodel").string());
        auto positive = readImage(dir / L"fixtures" / L"synthetic_game_qr.bmp");
        auto ordinary = readImage(dir / L"fixtures" / L"sample.bmp");
        assert(!positive.empty() && !ordinary.empty());
        auto p = scanner::vision::decodeAdaptive(detector, positive, 1900000000);
        assert(p.decoded >= 1 && p.valid >= 1 && p.attempts >= 1);
        auto n = scanner::vision::decodeAdaptive(detector, ordinary, 1900000000);
        assert(n.decoded >= 1 && n.valid == 0);
        auto empty = scanner::vision::decodeAdaptive(detector, cv::Mat(), 1900000000);
        assert(empty.decoded == 0 && empty.attempts == 0);
        std::cout << "Offline vision tests passed (synthetic QR codes only)\n";
        return 0;
    } catch (const cv::Exception& e) {
        std::cerr << "OpenCV test error: " << e.what() << "\n"; return 1;
    } catch (const std::exception& e) {
        std::cerr << "Vision test error: " << e.what() << "\n"; return 1;
    }
}
