#pragma once
// Scratch-directory helper shared by the tests.
//
// Tests must not assume %TEMP% is writable: sandboxes, locked-down profiles,
// corporate policies and AV products can redirect or deny it. In that case the
// old helpers either tripped a bare assert() or threw std::filesystem_error out
// of main(), which aborted the process and told nobody why.
//
// makeScratchDir() tries, in order:
//   1. BH3_TEST_TMP (explicit override, for CI or odd machines)
//   2. the directory holding the test executable (always writable: the build
//      just wrote the exe there)
//   3. std::filesystem::temp_directory_path()
// and, if every candidate fails, throws std::runtime_error listing each attempt
// with its Win32 error code.

#include <windows.h>

#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace test_support {

inline std::string utf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), out.data(), size,
                        nullptr, nullptr);
    return out;
}

inline std::filesystem::path executableDirectory() {
    wchar_t buffer[MAX_PATH * 4]{};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer)) return {};
    return std::filesystem::path(std::wstring(buffer, length)).parent_path();
}

// Creates and returns a unique, empty directory, or throws std::runtime_error.
inline std::filesystem::path makeScratchDir(const std::wstring& tag) {
    std::vector<std::filesystem::path> bases;
    if (const wchar_t* override = _wgetenv(L"BH3_TEST_TMP")) {
        if (*override) bases.emplace_back(override);
    }
    bases.push_back(executableDirectory());
    {
        std::error_code ec;
        const auto temp = std::filesystem::temp_directory_path(ec);
        if (!ec && !temp.empty()) bases.push_back(temp);
    }

    const std::wstring leaf =
        L"bh3-scratch-" + tag + L"-" + std::to_wstring(GetCurrentProcessId());
    std::string report;

    for (const auto& base : bases) {
        if (base.empty()) continue;
        std::error_code ec;
        const auto dir = base / leaf;
        std::filesystem::remove_all(dir, ec);
        ec.clear();
        std::filesystem::create_directories(dir, ec);
        if (!ec && std::filesystem::is_directory(dir)) return dir;

        DWORD win32 = ec.value() ? static_cast<DWORD>(ec.value()) : GetLastError();
        report += "\n  " + utf8(base.wstring()) + " -> error " + std::to_string(win32) + " (" +
                  std::system_category().message(static_cast<int>(win32)) + ")";
    }

    throw std::runtime_error("no writable scratch directory for tests; tried:" + report +
                             "\n  set BH3_TEST_TMP to a writable directory to override");
}

// Best-effort cleanup: never throws.
inline void removeScratchDir(const std::filesystem::path& dir) noexcept {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

} // namespace test_support
