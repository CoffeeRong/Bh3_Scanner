#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/wechat_qrcode.hpp>
#include "qr_parser.hpp"
#include <ctime>
#include <atomic>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
static std::atomic<bool> running{true};
static BOOL WINAPI controlHandler(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) { running.store(false); return TRUE; }
    return FALSE;
}
struct ScreenDC { HDC h = GetDC(nullptr); ~ScreenDC() { if (h) ReleaseDC(nullptr, h); } };
struct MemoryDC { HDC h; explicit MemoryDC(HDC source) : h(CreateCompatibleDC(source)) {} ~MemoryDC() { if (h) DeleteDC(h); } };
struct Bitmap { HBITMAP h = nullptr; ~Bitmap() { if (h) DeleteObject(h); } };
struct Selection {
    HDC dc; HGDIOBJ old;
    Selection(HDC d, HBITMAP bitmap) : dc(d), old(SelectObject(d, bitmap)) {}
    ~Selection() { if (old && old != HGDI_ERROR) SelectObject(dc, old); }
    bool valid() const { return old && old != HGDI_ERROR; }
};
struct Context {
    cv::wechat_qrcode::WeChatQRCode* detector;
    int monitors = 0, codes = 0, validGameCodes = 0, errors = 0;
    HMONITOR selectedMonitor = nullptr;
};
static BOOL CALLBACK scanMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM param) {
    auto& context = *reinterpret_cast<Context*>(param);
    if (context.selectedMonitor && monitor != context.selectedMonitor) return TRUE;
    ++context.monitors;
    try {
        MONITORINFO mi{}; mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(monitor, &mi)) { ++context.errors; return TRUE; }
        long long width = static_cast<long long>(mi.rcMonitor.right) - mi.rcMonitor.left;
        long long height = static_cast<long long>(mi.rcMonitor.bottom) - mi.rcMonitor.top;
        if (width <= 0 || height <= 0 || width > 32768 || height > 32768 || width * height * 4 > 512LL * 1024 * 1024) {
            ++context.errors; return TRUE;
        }
        ScreenDC screen;
        if (!screen.h) { ++context.errors; return TRUE; }
        MemoryDC memory(screen.h);
        if (!memory.h) { ++context.errors; return TRUE; }
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* pixels = nullptr;
        Bitmap bitmap;
        bitmap.h = CreateDIBSection(screen.h, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!bitmap.h || !pixels) { ++context.errors; return TRUE; }
        Selection selection(memory.h, bitmap.h);
        if (!selection.valid() || !BitBlt(memory.h, 0, 0, static_cast<int>(width), static_cast<int>(height),
                                          screen.h, mi.rcMonitor.left, mi.rcMonitor.top, SRCCOPY | CAPTUREBLT)
                               || !GdiFlush()) { ++context.errors; return TRUE; }
        cv::Mat bgra(static_cast<int>(height), static_cast<int>(width), CV_8UC4, pixels);
        cv::Mat bgr;
        cv::cvtColor(bgra, bgr, cv::COLOR_BGRA2BGR);
        const auto results = context.detector->detectAndDecode(bgr);
        const auto currentTime = std::time(nullptr);
        for (const auto& value : results) {
            if (value.empty()) continue;
            ++context.codes;
            if (currentTime != static_cast<std::time_t>(-1) &&
                scanner::parseQr(value, static_cast<std::int64_t>(currentTime))) ++context.validGameCodes;
        }
        return TRUE;
    } catch (const std::exception&) {
        // Avoid printing any image or QR contents.
        ++context.errors;
        return TRUE;
    } catch (...) {
        ++context.errors;
        return TRUE;
    }
}
// Polling-only game window discovery; matching a process name is not authentication.
struct ProcessHandle {
    HANDLE h;
    explicit ProcessHandle(HANDLE value) : h(value) {}
    ~ProcessHandle() { if (h) CloseHandle(h); }
    ProcessHandle(const ProcessHandle&) = delete;
    ProcessHandle& operator=(const ProcessHandle&) = delete;
};
struct WindowSearch {
    const std::vector<std::wstring>* names;
    HWND hwnd = nullptr;
    DWORD pid = 0;
    HMONITOR monitor = nullptr;
    std::wstring name;
    bool failed = false;
};
static BOOL CALLBACK findGameWindow(HWND hwnd, LPARAM argument) {
    auto& search = *reinterpret_cast<WindowSearch*>(argument);
    try {
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || GetAncestor(hwnd, GA_ROOT) != hwnd) return TRUE;
        RECT rect{};
        if (!GetWindowRect(hwnd, &rect) || static_cast<long long>(rect.right) - rect.left < 320 ||
            static_cast<long long>(rect.bottom) - rect.top < 240) return TRUE;
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(hwnd, &pid) || !pid) return TRUE;
        ProcessHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!process.h) return TRUE;
        std::vector<wchar_t> buffer(32768);
        DWORD size = static_cast<DWORD>(buffer.size());
        if (!QueryFullProcessImageNameW(process.h, 0, buffer.data(), &size)) return TRUE;
        const std::wstring name = fs::path(std::wstring(buffer.data(), size)).filename().wstring();
        for (const auto& expected : *search.names) {
            if (_wcsicmp(name.c_str(), expected.c_str()) != 0) continue;
            HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            if (!monitor) return TRUE;
            search.hwnd = hwnd; search.pid = pid; search.monitor = monitor; search.name = name;
            return FALSE;
        }
        return TRUE;
    } catch (...) { search.failed = true; return FALSE; }
}
static bool findTarget(WindowSearch& search) {
    const BOOL completed = EnumWindows(findGameWindow, reinterpret_cast<LPARAM>(&search));
    return !search.failed && (completed || search.hwnd);
}
static fs::path getExeDir() {
    std::vector<wchar_t> path(32768);
    DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) throw std::runtime_error("Cannot locate executable");
    return fs::path(std::wstring(path.data(), n)).parent_path();
}
int wmain(int argc, wchar_t** argv) {
    bool automatic = false;
    std::vector<std::wstring> names;
    if (argc > 1) {
        if (std::wstring(argv[1]) != L"--auto") {
            std::wcerr << L"Usage: live_scan_test.exe [--auto [process.exe ...]]\n"; return 2;
        }
        automatic = true;
        for (int i = 2; i < argc; ++i) names.emplace_back(argv[i]);
        if (names.empty()) names = {L"BH3.exe", L"YuanShen.exe", L"StarRail.exe", L"ZenlessZoneZero.exe"};
    }
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        std::cerr << "Warning: could not set per-monitor DPI awareness, error=" << GetLastError() << "\n";
    if (!SetConsoleCtrlHandler(controlHandler, TRUE)) {
        std::cerr << "Failed to install console control handler, error=" << GetLastError() << "\n"; return 1;
    }
    try {
        const auto models = getExeDir() / L"ScanModel";
        for (auto name : {L"detect.prototxt", L"detect.caffemodel", L"sr.prototxt", L"sr.caffemodel"})
            if (!fs::is_regular_file(models / name)) { std::wcerr << L"Model missing: " << (models / name).wstring() << L"\n"; return 1; }
        cv::wechat_qrcode::WeChatQRCode detector(
            (models / L"detect.prototxt").string(), (models / L"detect.caffemodel").string(),
            (models / L"sr.prototxt").string(), (models / L"sr.caffemodel").string());
        std::cout << "Live GDI + WeChat QR diagnostic. No images saved, no QR contents printed.\n"
                  << "Show the supplied test QR on a screen; Ctrl+C to stop.\n";
        if (automatic) std::cout << "Mode: wait for a matching window and scan its monitor.\n";
        else std::cout << "Mode: scan every monitor.\n";
        int lastMonitors = -1, lastCodes = -1, lastValid = -1, lastErrors = -1;
        int iterations = 0;
        HWND previousWindow = nullptr;
        HMONITOR previousMonitor = nullptr;
        bool waitingPrinted = false;
        while (running.load()) {
            HMONITOR selected = nullptr;
            if (automatic) {
                WindowSearch search{&names};
                if (!findTarget(search)) { std::cerr << "Window enumeration failed.\n"; return 1; }
                if (!search.hwnd) {
                    if (!waitingPrinted) std::cout << "Waiting for a matching visible window..." << std::endl;
                    waitingPrinted = true; previousWindow = nullptr; previousMonitor = nullptr;
                    lastMonitors = lastCodes = lastValid = lastErrors = -1;
                    for (int i = 0; i < 10 && running.load(); ++i) Sleep(100);
                    continue;
                }
                if (waitingPrinted || search.hwnd != previousWindow || search.monitor != previousMonitor) {
                    std::wcout << L"Window found: " << search.name << L" pid=" << search.pid
                               << L"; scanning its monitor." << std::endl;
                }
                waitingPrinted = false; previousWindow = search.hwnd; previousMonitor = search.monitor;
                selected = search.monitor;
            }
            Context ctx{&detector};
            ctx.selectedMonitor = selected;
            if (!EnumDisplayMonitors(nullptr, nullptr, scanMonitor, reinterpret_cast<LPARAM>(&ctx))) {
                std::cerr << "EnumDisplayMonitors failed, error=" << GetLastError() << "\n"; return 1;
            }
            if (!ctx.monitors) ++ctx.errors;
            if (ctx.monitors != lastMonitors || ctx.codes != lastCodes || ctx.validGameCodes != lastValid || ctx.errors != lastErrors || iterations % 15 == 0) {
                std::cout << "monitors=" << ctx.monitors << " decoded=" << ctx.codes << " valid_game_codes=" << ctx.validGameCodes << " errors=" << ctx.errors << std::endl;
                lastMonitors = ctx.monitors; lastCodes = ctx.codes; lastValid = ctx.validGameCodes; lastErrors = ctx.errors;
            }
            ++iterations;
            // Delay is after scanning, so actual scan rate depends on processing time.
            for (int i = 0; i < 10 && running.load(); ++i) Sleep(100);
        }
        std::cout << "Stopped.\n";
        return 0;
    } catch (const cv::Exception& e) {
        std::cerr << "OpenCV error: " << e.what() << "\n"; return 1;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n"; return 1;
    }
}
