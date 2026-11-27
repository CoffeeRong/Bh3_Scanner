#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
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
    Clock::time_point retryAt{};
    void reset() { staging.Reset(); duplication.Reset(); context.Reset(); device.Reset(); width = height = 0; }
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
static HRESULT grab(Display& d) {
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
    // Validate row-wise copying with GPU-provided pitch. Do not retain or save the pixels.
    std::vector<unsigned char> row(rowBytes);
    for (UINT y = 0; y < desc.Height; ++y)
        std::memcpy(row.data(), static_cast<const unsigned char*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch, rowBytes);
    ++d.frames;
    return S_OK;
}
static BOOL CALLBACK collectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM param) {
    auto* v = reinterpret_cast<std::vector<HMONITOR>*>(param);
    try { v->push_back(monitor); return TRUE; } catch (...) { return FALSE; }
}
int wmain() {
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        std::cerr << "DPI warning: " << GetLastError() << "\n";
    if (!SetConsoleCtrlHandler(controlHandler, TRUE)) { std::cerr << "Console handler failed: " << GetLastError() << "\n"; return 1; }
    std::cout << "DXGI capture/recovery diagnostic; no images saved. Ctrl+C stops.\n";
    std::map<HMONITOR, Display> displays;
    auto nextRefresh = Clock::now();
    auto nextReport = Clock::now();
    while (running.load()) {
        if (Clock::now() >= nextRefresh) {
            std::vector<HMONITOR> found;
            if (!EnumDisplayMonitors(nullptr, nullptr, collectMonitor, reinterpret_cast<LPARAM>(&found))) {
                std::cerr << "Display enumeration failed: " << GetLastError() << "\n"; return 1;
            }
            for (auto m : found) { auto& d = displays[m]; d.monitor = m; }
            for (auto it = displays.begin(); it != displays.end();) {
                bool exists = false; for (auto m : found) if (m == it->first) { exists = true; break; }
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
            HRESULT hr = grab(d);
            if (hr != DXGI_ERROR_WAIT_TIMEOUT && FAILED(hr)) {
                std::cerr << "Monitor " << static_cast<void*>(monitor) << " capture interrupted 0x" << std::hex << static_cast<unsigned long>(hr) << std::dec << "; rebuilding\n";
                d.reset(); d.delay();
            }
        }
        if (Clock::now() >= nextReport) {
            for (auto& [monitor, d] : displays)
                std::cout << "Monitor " << static_cast<void*>(monitor) << " frames=" << d.frames << " state=" << (d.duplication ? "capturing" : "recovering") << std::endl;
            if (displays.empty()) std::cout << "No monitors found; waiting.\n";
            nextReport = Clock::now() + std::chrono::seconds(5);
        }
        Sleep(100);
    }
    std::cout << "Stopped.\n";
    return 0;
}
