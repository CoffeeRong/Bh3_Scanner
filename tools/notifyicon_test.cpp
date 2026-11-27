// Diagnostic: registers a tray icon directly via Win32 Shell_NotifyIcon,
// bypassing Qt entirely. If this icon shows while the app's own tray icon does
// not, the problem is in Qt's tray implementation; if neither shows, the
// environment (explorer tray / security software) is at fault.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdio>

int main() {
    WNDCLASSW windowClass = {};
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = L"Bh3NotifyIconTest";
    RegisterClassW(&windowClass);
    const HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"", 0, 0, 0, 0, 0, nullptr,
                                        nullptr, windowClass.hInstance, nullptr);

    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uID = 1;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = WM_USER + 1;
    data.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512)); // IDI_INFORMATION
    wcscpy_s(data.szTip, L"Bh3 托盘对照测试（Win32 直加）");

    const BOOL added = Shell_NotifyIconW(NIM_ADD, &data);
    std::printf("Shell_NotifyIcon(NIM_ADD) -> %s (GetLastError=%lu)\n", added ? "成功" : "失败",
                added ? 0 : GetLastError());
    if (!added) {
        std::printf("按回车键关闭…");
        std::getchar();
        return 1;
    }
    std::printf("图标已注册 30 秒。请现在看任务栏右下角 ^ 展开区里有没有蓝色感叹号图标。\n");
    std::fflush(stdout);
    Sleep(30000);
    Shell_NotifyIconW(NIM_DELETE, &data);
    std::printf("已移除测试图标。\n按回车键关闭…");
    std::getchar();
    return 0;
}
