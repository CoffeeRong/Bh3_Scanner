// Polling-only window-discovery diagnostic. It does not read or modify a game.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cwchar>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

static std::atomic<bool> running{true};
static BOOL WINAPI onControl(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) { running.store(false); return TRUE; }
    return FALSE;
}
struct Handle {
    HANDLE value = nullptr;
    explicit Handle(HANDLE h) : value(h) {}
    ~Handle() { if (value) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
struct Window {
    DWORD pid = 0;
    std::wstring name;
    RECT rect{};
    HMONITOR monitor = nullptr;
};
struct ScanContext {
    const std::vector<std::wstring>* names;
    std::map<HWND, Window> windows;
    unsigned inaccessible = 0;
    bool callbackFailed = false;
};
static BOOL CALLBACK visit(HWND hwnd, LPARAM argument) {
    auto& context = *reinterpret_cast<ScanContext*>(argument);
    try {
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || GetAncestor(hwnd, GA_ROOT) != hwnd) return TRUE;
        RECT rect{};
        if (!GetWindowRect(hwnd, &rect)) return TRUE;
        if (static_cast<long long>(rect.right) - rect.left < 320 ||
            static_cast<long long>(rect.bottom) - rect.top < 240) return TRUE;
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(hwnd, &pid) || !pid) return TRUE;
        Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!process.value) { ++context.inaccessible; return TRUE; }
        std::vector<wchar_t> path(32768);
        DWORD size = static_cast<DWORD>(path.size());
        if (!QueryFullProcessImageNameW(process.value, 0, path.data(), &size)) {
            ++context.inaccessible; return TRUE;
        }
        std::wstring name = std::filesystem::path(std::wstring(path.data(), size)).filename().wstring();
        bool allowed = false;
        for (const auto& allowedName : *context.names)
            if (_wcsicmp(name.c_str(), allowedName.c_str()) == 0) { allowed = true; break; }
        if (!allowed) return TRUE;
        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        context.windows.emplace(hwnd, Window{pid, std::move(name), rect, monitor});
        return TRUE;
    } catch (...) {
        context.callbackFailed = true;
        return FALSE;
    }
}
static bool changed(const Window& a, const Window& b) {
    return a.pid != b.pid || a.name != b.name || a.monitor != b.monitor ||
        a.rect.left != b.rect.left || a.rect.top != b.rect.top ||
        a.rect.right != b.rect.right || a.rect.bottom != b.rect.bottom;
}
static void printEvent(const wchar_t* event, HWND hwnd, const Window& window) {
    const auto width = static_cast<long long>(window.rect.right) - window.rect.left;
    const auto height = static_cast<long long>(window.rect.bottom) - window.rect.top;
    std::wcout << event << L" process=" << window.name << L" pid=" << window.pid
               << L" hwnd=" << static_cast<const void*>(hwnd)
               << L" rect=(" << window.rect.left << L"," << window.rect.top
               << L"," << width << L"x" << height << L") monitor="
               << static_cast<const void*>(window.monitor) << std::endl;
}
int wmain(int argc, wchar_t** argv) {
    std::vector<std::wstring> names;
    for (int i = 1; i < argc; ++i) names.emplace_back(argv[i]);
    if (names.empty()) names = {L"BH3.exe", L"YuanShen.exe", L"StarRail.exe", L"ZenlessZoneZero.exe"};
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        std::wcerr << L"Warning: could not set per-monitor DPI awareness (error " << GetLastError() << L").\n";
    if (!SetConsoleCtrlHandler(onControl, TRUE)) {
        std::wcerr << L"SetConsoleCtrlHandler failed: " << GetLastError() << std::endl; return 1;
    }
    std::wcout << L"Watching (1 s polling). Ctrl+C to stop. Process names:";
    for (const auto& name : names) std::wcout << L" " << name;
    std::wcout << std::endl;
    std::map<HWND, Window> previous;
    bool first = true;
    while (running.load()) {
        ScanContext context{&names};
        if (!EnumWindows(visit, reinterpret_cast<LPARAM>(&context))) {
            std::wcerr << L"EnumWindows failed or callback could not finish. Error=" << GetLastError() << std::endl;
            return 1;
        }
        if (first && context.inaccessible) {
            std::wcout << L"Note: could not inspect " << context.inaccessible
                       << L" window process(es); permission restrictions may apply.\n";
        }
        first = false;
        for (const auto& [hwnd, old] : previous)
            if (!context.windows.contains(hwnd)) printEvent(L"CLOSED_OR_HIDDEN", hwnd, old);
        for (const auto& [hwnd, current] : context.windows) {
            auto old = previous.find(hwnd);
            if (old == previous.end()) printEvent(L"APPEARED", hwnd, current);
            else if (old->second.pid != current.pid) {
                printEvent(L"CLOSED_OR_HIDDEN", hwnd, old->second);
                printEvent(L"APPEARED", hwnd, current);
            } else if (changed(old->second, current)) printEvent(L"MOVED_OR_RESIZED", hwnd, current);
        }
        previous = std::move(context.windows);
        for (int i = 0; i < 10 && running.load(); ++i) Sleep(100);
    }
    std::wcout << L"Stopped.\n";
    return 0;
}
