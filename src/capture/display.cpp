#include "capture/display.hpp"

#include <opencv2/imgproc.hpp>

#include <filesystem>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

namespace scanner::capture {
namespace {
struct AcquiredFrame {
    IDXGIOutputDuplication* duplication;
    ~AcquiredFrame() {
        if (duplication) duplication->ReleaseFrame();
    }
};

struct MappedTexture {
    ID3D11DeviceContext* context;
    ID3D11Texture2D* texture;
    ~MappedTexture() { context->Unmap(texture, 0); }
};

struct ProcessHandle {
    HANDLE handle = nullptr;
    explicit ProcessHandle(HANDLE value) : handle(value) {}
    ~ProcessHandle() { if (handle) CloseHandle(handle); }
    ProcessHandle(const ProcessHandle&) = delete;
    ProcessHandle& operator=(const ProcessHandle&) = delete;
};

struct WindowSearch {
    const std::vector<std::wstring>* names = nullptr;
    std::optional<GameWindow> found;
    bool failed = false;
    unsigned visibleLarge = 0;  // visible, top-level, at least 320x240
    unsigned openDenied = 0;    // of those, OpenProcess refused (elevated owner)
    unsigned queryDenied = 0;   // of those, image name could not be queried
};

BOOL CALLBACK findGameWindowProc(HWND hwnd, LPARAM argument) {
    auto& search = *reinterpret_cast<WindowSearch*>(argument);
    try {
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || GetAncestor(hwnd, GA_ROOT) != hwnd) return TRUE;
        RECT rect{};
        if (!GetWindowRect(hwnd, &rect) ||
            static_cast<long long>(rect.right) - rect.left < 320 ||
            static_cast<long long>(rect.bottom) - rect.top < 240) {
            return TRUE;
        }
        ++search.visibleLarge;
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(hwnd, &pid) || !pid) return TRUE;
        ProcessHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!process.handle) {
            ++search.openDenied;
            return TRUE;
        }
        std::vector<wchar_t> buffer(32768);
        DWORD size = static_cast<DWORD>(buffer.size());
        if (!QueryFullProcessImageNameW(process.handle, 0, buffer.data(), &size)) {
            ++search.queryDenied;
            return TRUE;
        }
        const std::wstring name =
            std::filesystem::path(std::wstring(buffer.data(), size)).filename().wstring();
        for (const auto& expected : *search.names) {
            if (_wcsicmp(name.c_str(), expected.c_str()) != 0) continue;
            const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            if (!monitor) return TRUE;
            search.found = GameWindow{hwnd, monitor, pid, name};
            return FALSE;
        }
        return TRUE;
    } catch (...) {
        search.failed = true;
        return FALSE;
    }
}
} // namespace

HRESULT DisplayCapture::start() {
    reset();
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
            if (!desc.AttachedToDesktop || desc.Monitor != monitor_) continue;
            D3D_FEATURE_LEVEL level{};
            hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                   device_.GetAddressOf(), &level, context_.GetAddressOf());
            if (FAILED(hr)) { reset(); return hr; }
            ComPtr<IDXGIOutput1> output1;
            hr = output.As(&output1);
            if (FAILED(hr)) { reset(); return hr; }
            hr = output1->DuplicateOutput(device_.Get(), duplication_.GetAddressOf());
            if (FAILED(hr)) { reset(); return hr; }
            errors_ = 0;
            retryAt_ = {};
            return S_OK;
        }
    }
    return DXGI_ERROR_NOT_FOUND;
}

HRESULT DisplayCapture::grab(cv::Mat& bgr) {
    if (!duplication_ || !context_ || !device_) return E_UNEXPECTED;
    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    HRESULT hr = duplication_->AcquireNextFrame(80, &info, resource.GetAddressOf());
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return hr;
    if (FAILED(hr)) return hr;
    AcquiredFrame frame{duplication_.Get()};

    ComPtr<ID3D11Texture2D> image;
    hr = resource.As(&image);
    if (FAILED(hr)) return hr;
    D3D11_TEXTURE2D_DESC desc{};
    image->GetDesc(&desc);
    const auto bytes = static_cast<unsigned long long>(desc.Width) * desc.Height * 4ULL;
    if (!desc.Width || !desc.Height || bytes > 512ULL * 1024 * 1024 ||
        desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        return E_INVALIDARG;
    }
    if (!staging_ || width_ != desc.Width || height_ != desc.Height) {
        staging_.Reset();
        D3D11_TEXTURE2D_DESC stage = desc;
        stage.MipLevels = 1;
        stage.ArraySize = 1;
        stage.SampleDesc.Count = 1;
        stage.SampleDesc.Quality = 0;
        stage.Usage = D3D11_USAGE_STAGING;
        stage.BindFlags = 0;
        stage.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        stage.MiscFlags = 0;
        hr = device_->CreateTexture2D(&stage, nullptr, staging_.GetAddressOf());
        if (FAILED(hr)) return hr;
        width_ = desc.Width;
        height_ = desc.Height;
    }
    context_->CopyResource(staging_.Get(), image.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) return hr;
    MappedTexture unmap{context_.Get(), staging_.Get()};
    const std::size_t rowBytes = static_cast<std::size_t>(desc.Width) * 4;
    if (!mapped.pData || mapped.RowPitch < rowBytes) return E_FAIL;
    const cv::Mat bgra(static_cast<int>(desc.Height), static_cast<int>(desc.Width), CV_8UC4,
                       mapped.pData, mapped.RowPitch);
    cv::cvtColor(bgra, bgr, cv::COLOR_BGRA2BGR);
    return S_OK;
}

void DisplayCapture::reset() {
    staging_.Reset();
    duplication_.Reset();
    context_.Reset();
    device_.Reset();
    width_ = height_ = 0;
}

void DisplayCapture::delay() {
    static constexpr int kDelays[] = {100, 250, 500, 1000, 2000};
    const unsigned step = errors_ < 5 ? errors_ : 4;
    retryAt_ = Clock::now() + std::chrono::milliseconds(kDelays[step]);
    ++errors_;
}

std::optional<GameWindow> findGameWindow(const std::vector<std::wstring>& names,
                                         std::wstring* diagnostic) {
    WindowSearch search;
    search.names = &names;
    const BOOL completed = EnumWindows(findGameWindowProc, reinterpret_cast<LPARAM>(&search));
    if (diagnostic) {
        *diagnostic = L"可见大窗口=" + std::to_wstring(search.visibleLarge) +
                      L" 进程名不可查=" + std::to_wstring(search.openDenied + search.queryDenied) +
                      L" 匹配=" + (search.found ? L"1" : L"0") +
                      (search.failed || !completed ? L" 枚举中断" : L"");
    }
    if (search.failed || (!completed && !search.found)) return std::nullopt;
    return search.found;
}
} // namespace scanner::capture
