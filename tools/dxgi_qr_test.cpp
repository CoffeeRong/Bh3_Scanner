#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/wechat_qrcode.hpp>
#include "vision.hpp"
#include "decode_age.hpp"
#include <ctime>
#include <filesystem>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <vector>
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
static std::atomic<bool> running{true};
static BOOL WINAPI controlHandler(DWORD code) {
    if (code == CTRL_C_EVENT || code == CTRL_BREAK_EVENT) { running.store(false); return TRUE; }
    return FALSE;
}
struct Display {
    HMONITOR monitor = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIOutputDuplication> duplication;
    ComPtr<ID3D11Texture2D> staging;
    UINT width = 0, height = 0;
    unsigned errors = 0;
    unsigned long long frames = 0;
    int qrCodes = 0, validGameCodes = 0, decodeAttempts = 0;
    Clock::time_point nextDecodeAt{};
    scanner::DecodeAge lastDecode;
    Clock::time_point retryAt{};
    void reset() { staging.Reset(); duplication.Reset(); context.Reset(); device.Reset(); width = height = 0; qrCodes = validGameCodes = decodeAttempts = 0; lastDecode.clear(); }
    void delay() {
        constexpr int ms[] = {100, 250, 500, 1000, 2000};
        auto step = errors < 5 ? errors : 4;
        retryAt = Clock::now() + std::chrono::milliseconds(ms[step]);
        ++errors;
    }
};
static HRESULT startCapture(Display& d) {
    d.reset();
    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()));
    if (FAILED(hr)) return hr;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        hr = factory->EnumAdapters1(i, adapter.GetAddressOf());
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr)) return hr;
        for (UINT j = 0;; ++j) {
            ComPtr<IDXGIOutput> output;
            hr = adapter->EnumOutputs(j, output.GetAddressOf());
            if (hr == DXGI_ERROR_NOT_FOUND) break;
            if (FAILED(hr)) return hr;
            DXGI_OUTPUT_DESC desc{};
            hr = output->GetDesc(&desc);
            if (FAILED(hr)) return hr;
            if (!desc.AttachedToDesktop || desc.Monitor != d.monitor) continue;
            D3D_FEATURE_LEVEL level{};
            hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                   d.device.GetAddressOf(), &level, d.context.GetAddressOf());
            if (FAILED(hr)) { d.reset(); return hr; }
            ComPtr<IDXGIOutput1> output1;
            hr = output.As(&output1);
            if (FAILED(hr)) { d.reset(); return hr; }
            hr = output1->DuplicateOutput(d.device.Get(), d.duplication.GetAddressOf());
            if (FAILED(hr)) { d.reset(); return hr; }
            d.errors = 0;
            return S_OK;
        }
    }
    return DXGI_ERROR_NOT_FOUND;
}
struct AcquiredFrame {
    IDXGIOutputDuplication* duplication;
    ~AcquiredFrame() {
        HRESULT hr = duplication->ReleaseFrame();
        if (FAILED(hr)) std::cerr << "ReleaseFrame failed: 0x" << std::hex << static_cast<unsigned long>(hr) << std::dec << "\n";
    }
};
struct MappedTexture {
    ID3D11DeviceContext* context;
    ID3D11Texture2D* texture;
    ~MappedTexture() { context->Unmap(texture, 0); }
};
static HRESULT grab(Display& d, cv::Mat& decodedPixels) {
    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    HRESULT hr = d.duplication->AcquireNextFrame(100, &info, resource.GetAddressOf());
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return hr; // No frame acquired, therefore no ReleaseFrame.
    if (FAILED(hr)) return hr;
    AcquiredFrame frame{d.duplication.Get()};
    ComPtr<ID3D11Texture2D> image;
    hr = resource.As(&image);
    if (FAILED(hr)) return hr;
    D3D11_TEXTURE2D_DESC desc{};
    image->GetDesc(&desc);
    const auto bytes = static_cast<unsigned long long>(desc.Width) * desc.Height * 4ULL;
    if (!desc.Width || !desc.Height || bytes > 512ULL * 1024 * 1024 || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
        return E_INVALIDARG;
    if (!d.staging || d.width != desc.Width || d.height != desc.Height) {
        d.staging.Reset();
        D3D11_TEXTURE2D_DESC stage = desc;
        stage.MipLevels = 1; stage.ArraySize = 1; stage.SampleDesc.Count = 1; stage.SampleDesc.Quality = 0;
        stage.Usage = D3D11_USAGE_STAGING; stage.BindFlags = 0;
        stage.CPUAccessFlags = D3D11_CPU_ACCESS_READ; stage.MiscFlags = 0;
        hr = d.device->CreateTexture2D(&stage, nullptr, d.staging.GetAddressOf());
        if (FAILED(hr)) return hr;
        d.width = desc.Width; d.height = desc.Height;
    }
    d.context->CopyResource(d.staging.Get(), image.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = d.context->Map(d.staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) return hr;
    MappedTexture unmap{d.context.Get(), d.staging.Get()};
    const std::size_t rowBytes = static_cast<std::size_t>(desc.Width) * 4;
    if (!mapped.pData || mapped.RowPitch < rowBytes) return E_FAIL;
    // Build a stepped view and copy to an owned BGR image before Unmap/ReleaseFrame.
    cv::Mat bgra(static_cast<int>(desc.Height), static_cast<int>(desc.Width), CV_8UC4, mapped.pData, mapped.RowPitch);
    cv::cvtColor(bgra, decodedPixels, cv::COLOR_BGRA2BGR);
    ++d.frames;
    return S_OK;
}
static BOOL CALLBACK collectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM param) {
    auto* v = reinterpret_cast<std::vector<HMONITOR>*>(param);
    try { v->push_back(monitor); return TRUE; } catch (...) { return FALSE; }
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
        const std::wstring name = std::filesystem::path(std::wstring(buffer.data(), size)).filename().wstring();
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
static std::filesystem::path getExeDir() {
    std::vector<wchar_t> path(32768);
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) throw std::runtime_error("Cannot locate executable");
    return std::filesystem::path(std::wstring(path.data(), n)).parent_path();
}
int wmain(int argc, wchar_t** argv) {
    bool automatic = false;
    bool scanDisplaysUntilFirstGame = false;
    bool gameSeen = false;
    std::vector<std::wstring> names;
    if (argc > 1) {
        const std::wstring mode = argv[1];
        if (mode != L"--auto" && mode != L"--auto-continue") {
            std::wcerr << L"Usage: dxgi_qr_test.exe [--auto|--auto-continue [process.exe ...]]\n"; return 2;
        }
        automatic = true;
        scanDisplaysUntilFirstGame = mode == L"--auto-continue";
        for (int i = 2; i < argc; ++i) names.emplace_back(argv[i]);
        if (names.empty()) names = {L"BH3.exe", L"YuanShen.exe", L"StarRail.exe", L"ZenlessZoneZero.exe"};
    }
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        std::cerr << "DPI warning: " << GetLastError() << "\n";
    if (!SetConsoleCtrlHandler(controlHandler, TRUE)) { std::cerr << "Console handler failed: " << GetLastError() << "\n"; return 1; }
    const auto models = getExeDir() / L"ScanModel";
    for (auto name : {L"detect.prototxt", L"detect.caffemodel", L"sr.prototxt", L"sr.caffemodel"}) {
        if (!std::filesystem::is_regular_file(models / name)) { std::wcerr << L"Model missing: " << (models / name).wstring() << L"\n"; return 1; }
    }
    cv::wechat_qrcode::WeChatQRCode detector(
        (models / L"detect.prototxt").string(), (models / L"detect.caffemodel").string(),
        (models / L"sr.prototxt").string(), (models / L"sr.caffemodel").string());
    std::cout << "DXGI + QR diagnostic; no images saved, no QR content logged. Ctrl+C stops.\n";
    if (automatic) std::cout << "Mode: wait for target and scan its monitor.\n";
    else std::cout << "Mode: scan every monitor.\n";
    std::map<HMONITOR, Display> displays;
    HMONITOR selectedMonitor = nullptr;
    HWND selectedWindow = nullptr;
    bool waitingPrinted = false;
    auto nextSearch = Clock::now();
    auto nextRefresh = Clock::now();
    auto nextReport = Clock::now();
    while (running.load()) {
        if (automatic && Clock::now() >= nextSearch) {
            WindowSearch search{&names};
            if (!findTarget(search)) { std::cerr << "Window enumeration failed.\n"; return 1; }
            if (!search.hwnd) {
                const bool fallback = scanDisplaysUntilFirstGame && !gameSeen;
                if (!waitingPrinted) {
                    if (fallback) std::cout << "No target window yet; scanning all displays while watching..." << std::endl;
                    else std::cout << "Waiting for a matching visible window..." << std::endl;
                }
                waitingPrinted = true;
                if (selectedMonitor || !fallback) displays.clear();
                selectedMonitor = nullptr; selectedWindow = nullptr;
            } else {
                if (waitingPrinted || selectedWindow != search.hwnd || selectedMonitor != search.monitor) {
                    std::wcout << L"Window found: " << search.name << L" pid=" << search.pid
                               << L"; scanning its monitor." << std::endl;
                    displays.clear();
                    nextRefresh = Clock::now();
                }
                gameSeen = true;
                waitingPrinted = false; selectedWindow = search.hwnd; selectedMonitor = search.monitor;
            }
            nextSearch = Clock::now() + std::chrono::seconds(1);
        }
        if (automatic && !selectedMonitor && (!scanDisplaysUntilFirstGame || gameSeen)) { Sleep(100); continue; }
        if (Clock::now() >= nextRefresh) {
            std::vector<HMONITOR> found;
            if (!EnumDisplayMonitors(nullptr, nullptr, collectMonitor, reinterpret_cast<LPARAM>(&found))) {
                std::cerr << "Display enumeration failed: " << GetLastError() << "\n"; return 1;
            }
            for (auto m : found) {
                if (automatic && selectedMonitor && m != selectedMonitor) continue;
                auto& d = displays[m]; d.monitor = m;
            }
            for (auto it = displays.begin(); it != displays.end();) {
                bool exists = false;
                for (auto m : found) if (m == it->first && (!automatic || !selectedMonitor || m == selectedMonitor)) { exists = true; break; }
                if (!exists) it = displays.erase(it); else ++it;
            }
            nextRefresh = Clock::now() + std::chrono::seconds(2);
        }
        for (auto& [monitor, d] : displays) {
            if (!running.load()) break;
            if (!d.duplication && Clock::now() >= d.retryAt) {
                HRESULT hr = startCapture(d);
                if (FAILED(hr)) {
                    std::cerr << "Monitor " << static_cast<void*>(monitor) << " init failed 0x" << std::hex << static_cast<unsigned long>(hr) << std::dec << "; retrying\n";
                    d.delay(); continue;
                }
                std::cout << "Monitor " << static_cast<void*>(monitor) << " capture started\n";
            }
            if (!d.duplication) continue;
            cv::Mat pixels;
            HRESULT hr = E_FAIL;
            try { hr = grab(d, pixels); }
            catch (const cv::Exception&) { std::cerr << "Frame conversion failed; rebuilding.\n"; d.reset(); d.delay(); continue; }
            catch (const std::exception&) { std::cerr << "Frame capture failed; rebuilding.\n"; d.reset(); d.delay(); continue; }
            if (hr != DXGI_ERROR_WAIT_TIMEOUT && FAILED(hr)) {
                std::cerr << "Monitor " << static_cast<void*>(monitor) << " capture interrupted 0x" << std::hex << static_cast<unsigned long>(hr) << std::dec << "; rebuilding\n";
                d.reset(); d.delay();
            } else if (hr == S_OK && !pixels.empty() && Clock::now() >= d.nextDecodeAt) {
                d.nextDecodeAt = Clock::now() + std::chrono::seconds(1);
                try {
                    const auto now = std::time(nullptr);
                    if (now == static_cast<std::time_t>(-1)) {
                        d.qrCodes = d.validGameCodes = d.decodeAttempts = 0; d.lastDecode.clear();
                        std::cerr << "System time unavailable; cannot validate expiry.\n";
                    } else {
                        const auto result = scanner::vision::decodeAdaptive(detector, pixels, static_cast<std::int64_t>(now));
                        d.qrCodes = result.decoded; d.validGameCodes = result.valid; d.decodeAttempts = result.attempts;
                        d.lastDecode.mark(Clock::now());
                    }
                } catch (const cv::Exception&) { d.qrCodes = d.validGameCodes = d.decodeAttempts = 0; d.lastDecode.clear(); std::cerr << "QR decode error.\n"; }
                catch (const std::exception&) { d.qrCodes = d.validGameCodes = d.decodeAttempts = 0; d.lastDecode.clear(); std::cerr << "QR decode error.\n"; }
            }
        }
        if (Clock::now() >= nextReport) {
            for (auto& [monitor, d] : displays)
                std::cout << "Monitor " << static_cast<void*>(monitor) << " frames=" << d.frames << " decoded=" << d.qrCodes << " valid_game_codes=" << d.validGameCodes << " attempts=" << d.decodeAttempts << " decode_age_ms=" << d.lastDecode.ageMs(Clock::now()) << " state=" << (d.duplication ? "capturing" : "recovering") << std::endl;
            if (displays.empty()) std::cout << "No monitors found; waiting.\n";
            nextReport = Clock::now() + std::chrono::seconds(5);
        }
        Sleep(100);
    }
    std::cout << "Stopped.\n";
    return 0;
}
