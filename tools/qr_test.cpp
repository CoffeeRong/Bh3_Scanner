#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/wechat_qrcode.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
namespace fs = std::filesystem;
static fs::path exeDirectory() {
    std::vector<wchar_t> buf(32768);
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (!n || n >= buf.size()) throw std::runtime_error("Cannot get executable directory");
    return fs::path(std::wstring(buf.data(), n)).parent_path();
}
int wmain(int argc, wchar_t** argv) {
    if (argc > 2) { std::wcerr << L"Usage: qr_test.exe [image-path]\n"; return 2; }
    try {
        auto root = exeDirectory();
        fs::path imagePath = argc == 2 ? fs::path(argv[1]) : root / L"fixtures" / L"sample.bmp";
        fs::path models = root / L"ScanModel";
        for (auto file : {L"detect.prototxt", L"detect.caffemodel", L"sr.prototxt", L"sr.caffemodel"}) {
            if (!fs::is_regular_file(models / file)) { std::wcerr << L"Missing model: " << (models / file).wstring() << L"\n"; return 2; }
        }
        std::ifstream input(imagePath, std::ios::binary);
        if (!input) { std::wcerr << L"Cannot open input image: " << imagePath.wstring() << L"\n"; return 2; }
        std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        if (input.bad() || bytes.empty()) { std::wcerr << L"Input image is empty or unreadable.\n"; return 2; }
        auto image = cv::imdecode(bytes, cv::IMREAD_COLOR);
        if (image.empty()) { std::wcerr << L"Image format unsupported or file corrupt.\n"; return 2; }
        cv::wechat_qrcode::WeChatQRCode detector(
            (models / L"detect.prototxt").string(), (models / L"detect.caffemodel").string(),
            (models / L"sr.prototxt").string(), (models / L"sr.caffemodel").string());
        const auto values = detector.detectAndDecode(image);
        int decoded = 0;
        bool sampleFound = false;
        for (const auto& value : values) {
            if (!value.empty()) ++decoded;
            if (value == "scanner-test-only") sampleFound = true;
        }
        // Never print QR contents: game login codes can contain credentials.
        std::cout << "Decoded QR codes: " << decoded << "\n";
        if (argc == 1) {
            std::cout << "Built-in test QR: " << (sampleFound ? "PASS" : "FAIL") << "\n";
            return sampleFound ? 0 : 1;
        }
        return decoded > 0 ? 0 : 1;
    } catch (const cv::Exception& e) {
        std::cerr << "OpenCV error: " << e.what() << "\n"; return 2;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n"; return 2;
    }
}
