#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace scanner::capture {
// One monitor's Desktop Duplication session. All methods must be used from the
// same thread; the scanner owns one instance per monitor.
class DisplayCapture {
public:
    using Clock = std::chrono::steady_clock;

    explicit DisplayCapture(HMONITOR monitor) : monitor_(monitor) {}
    ~DisplayCapture() = default;
    DisplayCapture(const DisplayCapture&) = delete;
    DisplayCapture& operator=(const DisplayCapture&) = delete;

    HRESULT start();
    // S_OK with a BGR frame, DXGI_ERROR_WAIT_TIMEOUT when nothing changed, or a
    // failure that requires start() to be called again.
    HRESULT grab(cv::Mat& bgr);
    void reset();
    void delay();
    bool active() const { return duplication_ != nullptr; }
    bool ready() const { return Clock::now() >= retryAt_; }
    HMONITOR monitor() const { return monitor_; }
    unsigned errors() const { return errors_; }
    void clearErrors() { errors_ = 0; }

private:
    HMONITOR monitor_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    UINT width_ = 0, height_ = 0;
    unsigned errors_ = 0;
    Clock::time_point retryAt_{};
};

struct GameWindow {
    HWND hwnd = nullptr;
    HMONITOR monitor = nullptr;
    DWORD pid = 0;
    std::wstring name;
};

// Polling-only discovery. A matching process name is a convenience, not an
// authentication signal; the QR payload is still validated before use.
// `diagnostic` (optional) receives a one-line census of what the enumeration
// saw, for the mirrored debug log.
std::optional<GameWindow> findGameWindow(const std::vector<std::wstring>& names,
                                         std::wstring* diagnostic = nullptr);
} // namespace scanner::capture
