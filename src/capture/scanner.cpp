#include "capture/scanner.hpp"

#include "capture/display.hpp"
#include "decode_age.hpp"
#include "vision.hpp"

#include <opencv2/core.hpp>
#include <opencv2/wechat_qrcode.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <thread>
#include <utility>

namespace scanner::capture {
namespace {
using Clock = std::chrono::steady_clock;

std::uint64_t fnv1a(std::string_view value) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (unsigned char c : value) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    return hash;
}

// Mirrors window-discovery diagnostics into scanner_debug.log next to the exe,
// so a "waiting for game window" mystery can be answered from the file.
void appendDiscoveryDiagnostic(const std::wstring& text) {
    wchar_t exePath[MAX_PATH * 4] = {};
    const auto length = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
    if (!length || length >= std::size(exePath)) return;
    std::filesystem::path logFile =
        std::filesystem::path(exePath).parent_path() / L"scanner_debug.log";
    FILE* file = nullptr;
    if (_wfopen_s(&file, logFile.c_str(), L"a, ccs=UTF-8") != 0) return;
    const auto seconds = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &seconds);
    std::fwprintf(file, L"[%02d-%02d %02d:%02d:%02d] findGameWindow: %ls\n", local.tm_mon + 1,
                  local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec, text.c_str());
    std::fclose(file);
}

// 显示器矩形（虚拟桌面坐标）。自动确认门控要把帧内坐标映射成屏幕坐标。
ScreenBox monitorBox(HMONITOR monitor) {
    MONITORINFO info{};
    info.cbSize = sizeof(MONITORINFO);
    if (!GetMonitorInfoW(monitor, &info)) return {};
    return {info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right,
            info.rcMonitor.bottom};
}

// 窗口矩形（含边框/标题栏）：二维码出现在标题栏区域也算"在游戏窗口内"，
// 这与用户直觉一致，也避免把贴着边缘的正常码判到窗口外。
ScreenBox windowBox(HWND hwnd) {
    if (!hwnd) return {};
    RECT rect{};
    if (!GetWindowRect(hwnd, &rect)) return {};
    return {rect.left, rect.top, rect.right, rect.bottom};
}

std::vector<HMONITOR> collectMonitors() {
    std::vector<HMONITOR> monitors;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            reinterpret_cast<std::vector<HMONITOR>*>(data)->push_back(monitor);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&monitors));
    return monitors;
}

bool sameWindow(const std::optional<GameWindow>& a, const std::optional<GameWindow>& b) {
    if (a.has_value() != b.has_value()) return false;
    if (!a) return true;
    return a->hwnd == b->hwnd && a->monitor == b->monitor;
}
} // namespace

struct Scanner::Impl {
    Options options;
    Sink sink;
    std::thread thread;
    std::atomic_bool stop{false};
    std::atomic_bool running{false};

    void emit(Event event) {
        if (sink) sink(event);
    }
    void run();
};

bool Scanner::start(Options options, Sink sink, std::wstring& error) {
    if (impl_->running.load()) {
        error = L"扫码线程已在运行";
        return false;
    }
    for (const auto name : {L"detect.prototxt", L"detect.caffemodel", L"sr.prototxt", L"sr.caffemodel"}) {
        if (!std::filesystem::is_regular_file(options.modelDir / name)) {
            error = L"缺少二维码模型：" + (options.modelDir / name).wstring();
            return false;
        }
    }
    // OpenCV 的 WeChatQRCode 只接受 std::string 路径（Windows 上按 ANSI 代码页解释），
    // 非 ASCII 安装目录必然加载失败（整改 §9.1 #9）。提前给出可行动提示，
    // 而不是在解码线程里报一句"无法加载二维码模型"。
    {
        const std::wstring modelPath = options.modelDir.wstring();
        const bool nonAscii = std::any_of(modelPath.begin(), modelPath.end(),
                                          [](wchar_t c) { return c > 0x7f; });
        if (nonAscii) {
            error = L"程序所在路径含中文或其他非 ASCII 字符，二维码模型无法加载。"
                    L"请把程序移动到纯英文路径（如 D:\\Bh3_Scanner）后重试。";
            return false;
        }
    }
    if (options.processNames.empty()) error = L"未配置游戏进程名";
    if (!error.empty()) return false;

    impl_->options = std::move(options);
    impl_->sink = std::move(sink);
    impl_->stop.store(false);
    impl_->running.store(true);
    try {
        impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
    } catch (const std::exception&) {
        impl_->running.store(false);
        error = L"无法启动扫码线程";
        return false;
    }
    return true;
}

void Scanner::stop() {
    impl_->stop.store(true);
    if (impl_->thread.joinable()) impl_->thread.join();
    impl_->running.store(false);
}

bool Scanner::running() const { return impl_->running.load(); }

Scanner::Scanner() : impl_(std::make_unique<Impl>()) {}

Scanner::~Scanner() { stop(); }

void Scanner::Impl::run() {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::unique_ptr<cv::wechat_qrcode::WeChatQRCode> detector;
    try {
        detector = std::make_unique<cv::wechat_qrcode::WeChatQRCode>(
            (options.modelDir / L"detect.prototxt").string(),
            (options.modelDir / L"detect.caffemodel").string(),
            (options.modelDir / L"sr.prototxt").string(),
            (options.modelDir / L"sr.caffemodel").string());
    } catch (const std::exception&) {
        emit(Event{Event::Kind::Fatal, Status::Stopped, {}, {}, false, L"无法加载二维码模型"});
        running.store(false);
        return;
    }

    Status status = Status::Idle;
    auto setStatus = [&](Status next) {
        if (status == next) return;
        status = next;
        emit(Event{Event::Kind::Status, next, {}, {}, false, {}});
    };
    setStatus(Status::Searching);

    std::map<HMONITOR, std::unique_ptr<DisplayCapture>> displays;
    std::map<HMONITOR, Clock::time_point> nextDecode;
    std::vector<HMONITOR> monitors;
    std::optional<GameWindow> game;
    auto nextFind = Clock::now();
    auto nextRefresh = Clock::now();
    auto nextDiscoveryDiag = Clock::now();
    std::deque<std::pair<std::uint64_t, Clock::time_point>> recent;

    while (!stop.load()) {
        const auto now = Clock::now();
        if (options.autoDetect && now >= nextFind) {
            std::optional<GameWindow> found;
            try {
                std::wstring diagnostic;
                found = findGameWindow(options.processNames, &diagnostic);
                if (!found) {
                    if (Clock::now() >= nextDiscoveryDiag) {
                        appendDiscoveryDiagnostic(diagnostic);
                        nextDiscoveryDiag = Clock::now() + std::chrono::seconds(10);
                    }
                }
            } catch (...) {
                found.reset();
            }
            if (!sameWindow(found, game)) {
                game = found;
                displays.clear();
                nextDecode.clear();
                emit(Event{Event::Kind::GameWindow, status, {}, found ? found->name : std::wstring{},
                           found.has_value(), {}});
            }
            nextFind = now + std::chrono::seconds(1);
        }
        if (options.autoDetect && !game) {
            setStatus(Status::Searching);
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            continue;
        }
        if (now >= nextRefresh) {
            monitors = collectMonitors();
            nextRefresh = now + std::chrono::seconds(2);
        }

        std::vector<HMONITOR> targets;
        if (options.autoDetect) {
            targets.push_back(game->monitor);
        } else {
            targets = monitors;
        }
        for (auto it = displays.begin(); it != displays.end();) {
            if (std::find(targets.begin(), targets.end(), it->first) == targets.end()) {
                nextDecode.erase(it->first);
                it = displays.erase(it);
            } else {
                ++it;
            }
        }
        for (HMONITOR monitor : targets) {
            if (!displays.contains(monitor)) {
                displays.emplace(monitor, std::make_unique<DisplayCapture>(monitor));
            }
        }

        bool anyActive = false;
        for (HMONITOR monitor : targets) {
            if (stop.load()) break;
            auto& display = *displays.at(monitor);
            if (!display.active()) {
                if (!display.ready()) continue;
                const HRESULT hr = display.start();
                if (FAILED(hr)) {
                    display.delay();
                    continue;
                }
                nextDecode[monitor] = Clock::now();
            }
            cv::Mat frame;
            HRESULT hr = E_FAIL;
            try {
                hr = display.grab(frame);
            } catch (const std::exception&) {
                display.reset();
                display.delay();
                continue;
            }
            if (hr != DXGI_ERROR_WAIT_TIMEOUT && FAILED(hr)) {
                display.reset();
                display.delay();
                continue;
            }
            anyActive = true;
            // Announce recovery before the first payload so it is not dropped
            // by the session while the capture worker de-duplicates that frame.
            setStatus(Status::Capturing);
            if (hr != S_OK || frame.empty()) continue;
            const auto decodeNow = Clock::now();
            const auto scheduled = nextDecode.find(monitor);
            if (scheduled != nextDecode.end() && decodeNow < scheduled->second) continue;
            nextDecode[monitor] = decodeNow + std::chrono::milliseconds(std::max(200, options.decodeIntervalMs));
            try {
                const std::int64_t wall = static_cast<std::int64_t>(std::time(nullptr));
                if (wall <= 0) continue;
                const auto result = vision::decodeAdaptiveWithPayloads(*detector, frame, wall);
                // 门控用的屏幕坐标（设计 D-10）：帧内坐标 + 显示器原点。
                // 未跟随窗口时 gameWindow 为空，调用方据此拒绝自动确认（fail-closed）。
                const ScreenBox monitorScreen = monitorBox(monitor);
                const ScreenBox gameScreen =
                    (options.autoDetect && game) ? windowBox(game->hwnd) : ScreenBox{};
                for (std::size_t i = 0; i < result.payloads.size(); ++i) {
                    const std::string& payload = result.payloads[i];
                    const std::uint64_t hash = fnv1a(payload);
                    const auto duplicate = std::find_if(recent.begin(), recent.end(),
                                                        [&](const auto& item) { return item.first == hash; });
                    if (duplicate != recent.end()) continue;
                    recent.emplace_back(hash, decodeNow);
                    Event event;
                    event.kind = Event::Kind::Payload;
                    event.status = status;
                    event.payload = payload;
                    if (i < result.boxes.size() && !result.boxes[i].empty()) {
                        const cv::Rect& box = result.boxes[i];
                        event.qrBox = {monitorScreen.left + box.x, monitorScreen.top + box.y,
                                       monitorScreen.left + box.x + box.width,
                                       monitorScreen.top + box.y + box.height};
                    }
                    event.gameWindow = gameScreen;
                    emit(event);
                }
            } catch (const std::exception&) {
                // A decode failure must not tear down capture; the next frame retries.
            }
        }
        while (!recent.empty() && Clock::now() - recent.front().second > std::chrono::seconds(20)) {
            recent.pop_front();
        }
        setStatus(anyActive ? Status::Capturing
                            : ((options.autoDetect && !game) ? Status::Searching : Status::Recovering));
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    setStatus(Status::Stopped);
    running.store(false);
}
} // namespace scanner::capture
