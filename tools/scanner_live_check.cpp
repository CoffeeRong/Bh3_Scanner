// Live reproduction of the desktop app's capture path: the same Scanner class,
// the same options the app builds (modelDir next to the exe, BH3.exe, auto
// detect). Prints every event as it arrives so a silent discovery can be told
// apart from a model-load failure. Not registered with ctest.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>

#include "capture/scanner.hpp"

namespace {
const char* statusName(scanner::capture::Status status) {
    using S = scanner::capture::Status;
    switch (status) {
        case S::Idle: return "Idle";
        case S::Searching: return "Searching";
        case S::Capturing: return "Capturing";
        case S::Recovering: return "Recovering";
        case S::Stopped: return "Stopped";
    }
    return "?";
}
} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
    wchar_t exePath[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
    const std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();

    scanner::capture::Options options;
    options.modelDir = exeDir / L"ScanModel";
    options.processNames = {L"BH3.exe"};
    options.autoDetect = true;

    std::printf("Bh3_Scanner scanner_live_check\nmodelDir: %ls\npolling BH3.exe for 20 s...\n\n",
                options.modelDir.c_str());

    scanner::capture::Scanner scanner;
    std::wstring error;
    const bool started = scanner.start(
        options,
        [](const scanner::capture::Event& event) {
            switch (event.kind) {
                case scanner::capture::Event::Kind::Status:
                    std::printf("[status] %s\n", statusName(event.status));
                    break;
                case scanner::capture::Event::Kind::GameWindow:
                    std::printf("[window] found=%d name=%ls\n", event.found ? 1 : 0,
                                event.name.c_str());
                    break;
                case scanner::capture::Event::Kind::Payload:
                    std::printf("[payload] decoded (%zu bytes, masked)\n", event.payload.size());
                    break;
                case scanner::capture::Event::Kind::Fatal:
                    std::printf("[fatal] %ls\n", event.message.c_str());
                    break;
            }
            std::fflush(stdout);
        },
        error);
    if (!started) {
        std::printf("start FAILED: %ls\n按回车键关闭窗口…", error.c_str());
        std::getchar();
        return 1;
    }
    std::this_thread::sleep_for(std::chrono::seconds(20));
    std::printf("\nrunning=%d\n按回车键关闭窗口…", scanner.running() ? 1 : 0);
    std::fflush(stdout);
    std::getchar();
    scanner.stop();
    return 0;
}
