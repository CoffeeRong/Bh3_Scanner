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
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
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
    std::string directory;  // 选定目录（无尾分隔符）；Source::None 时为空
    std::string warning;    // 非致命说明（如环境变量被忽略的原因），供日志展示
};

using Probe = std::function<bool(const std::string& directory)>;

// UTF-8 → path（显式 char8_t 转换，避免 ANSI 代码页误读——整改 §9.1 #9 的路径纪律）。
inline std::filesystem::path pathFromUtf8(const std::string& value) {
    return std::filesystem::path(reinterpret_cast<const char8_t*>(value.c_str()));
}

inline std::string trimSeparators(const std::string& path) {
    std::size_t end = path.size();
    while (end > 0 && (path[end - 1] == '/' || path[end - 1] == '\\')) --end;
    return path.substr(0, end);
}

// 预检（不做 I/O）：BH3_DATA_DIR 只接受盘符绝对路径；UNC（\\server）、
// 设备路径（\\.\、\\??\）与相对路径一律拒绝（整改 §9.1 #4）。
inline bool isValidOverride(const std::string& value) {
    if (value.size() < 3) return false;
    if ((value[0] == '\\' && value[1] == '\\') || (value[0] == '/' && value[1] == '/'))
        return false;
    const bool drive = std::isalpha(static_cast<unsigned char>(value[0])) != 0 &&
                       value[1] == ':' && (value[2] == '\\' || value[2] == '/');
    return drive;
}

// 默认探测：创建目录并写入/删除探针文件验证可写。
inline bool defaultProbe(const std::string& directory) {
    if (directory.empty()) return false;
    std::error_code ec;
    const auto dir = pathFromUtf8(directory);
    std::filesystem::create_directories(dir, ec);
    if (ec) return false;
    const auto probe = dir / ".__data_probe";
    {
        std::ofstream file(probe, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file << 'p';
        file.close();
        if (!file) return false;
    }
    std::filesystem::remove(probe, ec);
    return true;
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
        const std::string dir = trimSeparators(options.exeDir) + "/data";
        if (writable(dir)) {
            result.source = Source::ExeData;
            result.directory = dir;
            return result;
        }
    }

    if (!options.appDataBase.empty()) {
        const std::string dir = trimSeparators(options.appDataBase) + "/Bh3_Scanner";
        if (writable(dir)) {
            result.source = Source::AppDataFallback;
            result.directory = dir;
            return result;
        }
    }

    return result; // Source::None：三层全部不可用，由调用方决定降级行为并明示
}

} // namespace scanner::data_dir
