// Vault self-check: proves where the account vault lives and that save/load
// round-trips work on this machine. Uses a scratch directory for the actual
// write test (never touches real account data) and only reports the real
// default path's existence.
//
// Usage: vault_selfcheck.exe

#include <filesystem>
#include <cstdio>
#include <string>

#include "account/store.hpp"
#include "util/random.hpp"
#include "util/text.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace {
std::string wideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                         nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), size,
                        nullptr, nullptr);
    return out;
}
} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);

    std::string error;
    const auto defaultPath = scanner::account::Store::defaultPath(error);
    std::printf("1. 账号库默认路径：\n");
    if (!error.empty()) {
        std::printf("   定位失败：%s\n", error.c_str());
    } else {
        std::printf("   %s\n", wideToUtf8(defaultPath.wstring()).c_str());
        std::error_code ec;
        const bool exists = std::filesystem::exists(defaultPath, ec);
        std::printf("   文件当前状态：%s\n", ec ? "无法访问" : exists ? "已存在" : "不存在（从未成功保存过）");
        if (exists) {
            WIN32_FILE_ATTRIBUTE_DATA attr{};
            if (GetFileAttributesExW(defaultPath.c_str(), GetFileExInfoStandard, &attr)) {
                SYSTEMTIME st{};
                FILETIME local{};
                FileTimeToLocalFileTime(&attr.ftLastWriteTime, &local);
                FileTimeToSystemTime(&local, &st);
                std::printf("   最后写入：%04u-%02u-%02u %02u:%02u:%02u\n", st.wYear, st.wMonth,
                            st.wDay, st.wHour, st.wMinute, st.wSecond);
            }
        }
        const auto parent = defaultPath.parent_path();
        std::printf("   同目录其他文件：\n");
        std::error_code listEc;
        for (const auto& entry : std::filesystem::directory_iterator(parent, listEc)) {
            std::printf("     %s\n", wideToUtf8(entry.path().filename().wstring()).c_str());
        }
        if (listEc) std::printf("     （目录不存在或无法列出）\n");
    }

    std::printf("\n2. 本进程环境变量 LOCALAPPDATA：\n");
    char buffer[MAX_PATH] = {};
    const UINT n = GetEnvironmentVariableA("LOCALAPPDATA", buffer, sizeof(buffer));
    std::printf("   %s\n", n > 0 && n < sizeof(buffer) ? buffer : "（未设置）");

    std::printf("\n3. 沙箱目录里的 save/load 回环（不碰真实账号数据）：\n");
    char tempPath[MAX_PATH] = {};
    GetTempPathA(sizeof(tempPath), tempPath);
    const auto scratch = std::filesystem::path(tempPath) / ("bh3-vault-selfcheck-" + scanner::random::uuidV4().substr(0, 8));
    std::error_code ec;
    std::filesystem::create_directories(scratch, ec);
    const auto vaultFile = scratch / "accounts.dat";

    scanner::account::Account account;
    account.id = scanner::random::uuidV4();
    account.uid = "123456789";
    account.mid = "selfcheck-mid";
    account.stoken = "selfcheck-stoken";
    account.channel = scanner::account::Channel::Official;
    account.createdAt = scanner::text::nowSeconds();

    scanner::account::Store store(vaultFile);
    std::string saveError;
    const bool saved = store.save({account}, saveError);
    std::printf("   save: %s %s\n", saved ? "成功" : "失败", saveError.c_str());

    const auto loaded = store.load();
    std::printf("   load: ok=%s damaged=%s count=%zu\n", loaded.ok ? "true" : "false",
                loaded.damaged ? "true" : "false", loaded.accounts.size());
    if (!loaded.accounts.empty()) {
        std::printf("   round-trip stoken: %s\n",
                    loaded.accounts.front().stoken == "selfcheck-stoken" ? "一致 ✓" : "不一致 ✗");
    }
    std::filesystem::remove_all(scratch, ec);

    std::printf("\n按回车键关闭窗口…");
    std::fflush(stdout);
    std::getchar();
    return saved && loaded.ok && !loaded.accounts.empty() ? 0 : 1;
}
