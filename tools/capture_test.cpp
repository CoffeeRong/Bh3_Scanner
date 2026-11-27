// Single-shot GDI monitor capture diagnostic. No network access.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>
#include <cstdint>
#include <iomanip>

namespace fs = std::filesystem;
struct ScreenDC {
    HDC value = GetDC(nullptr);
    ~ScreenDC() { if (value) ReleaseDC(nullptr, value); }
};
struct MemoryDC {
    HDC value = nullptr;
    explicit MemoryDC(HDC screen) : value(CreateCompatibleDC(screen)) {}
    ~MemoryDC() { if (value) DeleteDC(value); }
};
struct Bitmap {
    HBITMAP value = nullptr;
    ~Bitmap() { if (value) DeleteObject(value); }
};
struct Selection {
    HDC dc = nullptr;
    HGDIOBJ old = nullptr;
    Selection(HDC d, HBITMAP b) : dc(d), old(SelectObject(d, b)) {}
    ~Selection() { if (old && old != HGDI_ERROR) SelectObject(dc, old); }
    bool valid() const { return old && old != HGDI_ERROR; }
};
struct Context {
    fs::path directory;
    unsigned total = 0;
    unsigned failed = 0;
};
static bool saveMonitor(const RECT& rect, const fs::path& path) {
    const long long width64 = static_cast<long long>(rect.right) - rect.left;
    const long long height64 = static_cast<long long>(rect.bottom) - rect.top;
    if (width64 <= 0 || height64 <= 0 || width64 > 32768 || height64 > 32768) {
        std::wcerr << L"Invalid monitor dimensions.\n"; return false;
    }
    const auto bytes64 = static_cast<std::uint64_t>(width64) * static_cast<std::uint64_t>(height64) * 4;
    // Keep this diagnostic bounded, and within BMP's 32-bit file size field.
    if (bytes64 > 512ULL * 1024 * 1024 || bytes64 + 54 > std::numeric_limits<DWORD>::max()) {
        std::wcerr << L"Monitor image is too large.\n"; return false;
    }
    int width = static_cast<int>(width64), height = static_cast<int>(height64);
    ScreenDC screen;
    if (!screen.value) { std::wcerr << L"GetDC failed: " << GetLastError() << L"\n"; return false; }
    MemoryDC memory(screen.value);
    if (!memory.value) { std::wcerr << L"CreateCompatibleDC failed: " << GetLastError() << L"\n"; return false; }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; // top-down image
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    Bitmap bitmap;
    bitmap.value = CreateDIBSection(screen.value, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap.value || !pixels) { std::wcerr << L"CreateDIBSection failed: " << GetLastError() << L"\n"; return false; }
    Selection selection(memory.value, bitmap.value);
    if (!selection.valid()) { std::wcerr << L"SelectObject failed.\n"; return false; }
    if (!BitBlt(memory.value, 0, 0, width, height, screen.value, rect.left, rect.top, SRCCOPY | CAPTUREBLT)) {
        std::wcerr << L"BitBlt failed: " << GetLastError() << L"\n"; return false;
    }
    if (!GdiFlush()) { std::wcerr << L"GdiFlush failed.\n"; return false; }
    BITMAPFILEHEADER fileHeader{};
    fileHeader.bfType = 0x4d42;
    fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fileHeader.bfSize = static_cast<DWORD>(fileHeader.bfOffBits + bytes64);
    info.bmiHeader.biSizeImage = static_cast<DWORD>(bytes64);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) { std::wcerr << L"Cannot open output file: " << path.wstring() << L"\n"; return false; }
    out.write(reinterpret_cast<const char*>(&fileHeader), sizeof(fileHeader));
    out.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader));
    out.write(static_cast<const char*>(pixels), static_cast<std::streamsize>(bytes64));
    out.close();
    if (!out) { std::wcerr << L"Failed to write file: " << path.wstring() << L"\n"; return false; }
    std::wcout << L"Saved " << path.wstring() << L" (" << width << L" x " << height << L")\n";
    return true;
}
static BOOL CALLBACK captureMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM user) {
    auto& context = *reinterpret_cast<Context*>(user);
    ++context.total;
    MONITORINFO info{}; info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        std::wcerr << L"GetMonitorInfoW failed: " << GetLastError() << L"\n";
        ++context.failed; return TRUE;
    }
    std::wostringstream name;
    name << L"monitor_" << std::setfill(L'0') << std::setw(2) << context.total << L".bmp";
    if (!saveMonitor(info.rcMonitor, context.directory / name.str())) ++context.failed;
    return TRUE;
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::wcerr << L"Usage: capture_test.exe <output-directory>\n";
        return 2;
    }
    // Call before enumerating monitors or creating any windows.
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        std::wcerr << L"Warning: unable to set per-monitor DPI awareness (error " << GetLastError()
                   << L"). Image dimensions may be inaccurate.\n";
    }
    try {
        Context context{fs::path(argv[1])};
        fs::create_directories(context.directory);
        if (!EnumDisplayMonitors(nullptr, nullptr, captureMonitor, reinterpret_cast<LPARAM>(&context))) {
            std::wcerr << L"EnumDisplayMonitors failed: " << GetLastError() << L"\n"; return 1;
        }
        if (!context.total || context.failed) {
            std::wcerr << L"Captured " << context.total - context.failed << L" of " << context.total << L" monitors.\n";
            return 1;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Capture failed: " << e.what() << '\n'; return 1;
    }
}
