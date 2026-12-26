#pragma once
// 数据目录解析（设计 §4.5，整改 §9.1 #2/#4）：全部持久化数据随程序目录走，
// 用户删除程序文件夹即删除全部数据。
//
// 优先级（从高到低）：
//   1. BH3_DATA_DIR 环境变量（逃生舱；须为盘符绝对路径，拒绝 UNC 与设备路径）
//   2. <exe 目录>\data\（可创建且可写时）
//   3. %LOCALAPPDATA%\Bh3_Scanner\（兜底；exe 目录不可写时，日志与设置页明示）
//
// 纯逻辑 + 探测注入：无 Qt；defaultProbe 是唯一触碰真实文件系统的路径，
// 测试用注入探针做确定性单测（tests/data_dir_tests.cpp）。
#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>

namespace scanner::data_dir {

enum class Source { None, EnvOverride, ExeData, AppDataFallback };

struct Options {
    std::string envValue;    // BH3_DATA_DIR 原始值（空 = 未设置）
    std::string exeDir;      // 进程 exe 所在目录（UTF-8）
    std::string appDataBase; // %LOCALAPPDATA% 根（UTF-8）
};

struct Result {
    Source source = Source::None;
    std::string directory;  // 选定目录（仅盘符根目录保留尾分隔符）；Source::None 时为空
    std::string warning;    // 非致命说明（如环境变量被忽略的原因），供日志展示
};

using Probe = std::function<bool(const std::string& directory)>;

// UTF-8 → path（显式 char8_t 转换，避免 ANSI 代码页误读——整改 §9.1 #9 的路径纪律）。
inline std::filesystem::path pathFromUtf8(const std::string& value) {
    return std::filesystem::path(reinterpret_cast<const char8_t*>(value.c_str()));
}

// 预检（不做 I/O）：BH3_DATA_DIR 只接受盘符绝对路径；UNC（\\server）、
// 设备路径（\\.\、\\??\）与相对路径一律拒绝（整改 §9.1 #4）。
inline bool isValidOverride(const std::string& value) {
    if (value.size() < 3) return false;
    const char letter = value[0];
    return ((letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z')) &&
           value[1] == ':' && (value[2] == '\\' || value[2] == '/');
}

inline std::string trimSeparators(const std::string& path) {
    // D:\ 是盘符根目录，D: 是该盘的当前工作目录。
    const std::size_t minimum = isValidOverride(path) ? 3 : 0;
    std::size_t end = path.size();
    while (end > minimum && (path[end - 1] == '/' || path[end - 1] == '\\')) --end;
    return path.substr(0, end);
}

inline std::string childDirectory(const std::string& base, const char* name) {
    std::string dir = trimSeparators(base);
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
    return dir + name;
}

// 默认探测：创建目录并写入/删除探针文件验证可写。
inline bool defaultProbe(const std::string& directory) {
    if (directory.empty()) return false;
    std::error_code ec;
    const auto dir = pathFromUtf8(directory);
    std::filesystem::create_directories(dir, ec);
    if (ec) return false;
    // 只写入本次新建的文件，避免误删目录里原有的同名文件或其他进程的探针。
    const auto probe = dir / (L".__data_probe-" + std::to_wstring(GetCurrentProcessId()) +
                              L"-" + std::to_wstring(GetCurrentThreadId()));
    const HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool success = WriteFile(file, "p", 1, &written, nullptr) && written == 1;
    return CloseHandle(file) && success;
}

// 解析数据目录。probe 为空时使用 defaultProbe；三层全失败 → Source::None。
inline Result resolve(const Options& options, const Probe& probe = {}) {
    const auto& writable = probe ? probe : defaultProbe;
    Result result;

    if (!options.envValue.empty()) {
        if (!isValidOverride(options.envValue)) {
            result.warning = "BH3_DATA_DIR 已忽略（须为盘符绝对路径，不接受 UNC/设备路径）";
        } else {
            const std::string dir = trimSeparators(options.envValue);
            if (writable(dir)) {
                result.source = Source::EnvOverride;
                result.directory = dir;
                return result;
            }
            result.warning = "BH3_DATA_DIR 目录不可写，已忽略";
        }
    }

    if (!options.exeDir.empty()) {
        const std::string dir = childDirectory(options.exeDir, "data");
        if (writable(dir)) {
            result.source = Source::ExeData;
            result.directory = dir;
            return result;
        }
    }

    if (!options.appDataBase.empty()) {
        const std::string dir = childDirectory(options.appDataBase, "Bh3_Scanner");
        if (writable(dir)) {
            result.source = Source::AppDataFallback;
            result.directory = dir;
            return result;
        }
    }

    return result; // Source::None：三层全部不可用，由调用方决定降级行为并明示
}

} // namespace scanner::data_dir
