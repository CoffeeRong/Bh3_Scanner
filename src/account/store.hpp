#pragma once
#include "account/model.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace scanner::data_dir {
struct Result;
}

namespace scanner::account {
struct StoreResult {
    bool ok = false;
    bool missing = false;   // no vault file yet: an empty account list is valid
    bool damaged = false;   // file exists but cannot be decrypted or parsed
    std::string error;
    std::string legacyCleanup; // 非空 = 0.4.x 旧账号库清退失败的原因（供活动日志展示）
    std::vector<Account> accounts;
};

// Encrypted account vault. The whole document is a DPAPI blob, written through
// the existing atomic vault writer, so no plaintext credential ever touches disk.
class Store {
public:
    explicit Store(std::filesystem::path file);

    StoreResult load();
    bool save(const std::vector<Account>& accounts, std::string& error) const;

    // Moves a damaged vault aside so the user can start over without losing the
    // bytes silently; returns the new path, or empty on failure.
    std::filesystem::path quarantine() const;

    const std::filesystem::path& path() const { return file_; }
    static std::filesystem::path pathForDataDir(const data_dir::Result& dataDir,
                                                std::string& error);
    static std::filesystem::path defaultPath(std::string& error);

    // 0.4.x 旧账号库位置的迁移源。必须显式设置（生产由 main.cpp 注入真实旧位置；
    // 测试指向不存在的路径）——默认为空，不迁移，避免测试/意外场景触碰真实用户库。
    void setLegacyPath(const std::filesystem::path& path);

private:
    std::filesystem::path file_;
    std::filesystem::path legacyPath_;
};
} // namespace scanner::account
