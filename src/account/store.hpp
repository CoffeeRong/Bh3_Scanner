#pragma once
#include "account/model.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace scanner::account {
struct StoreResult {
    bool ok = false;
    bool missing = false;   // no vault file yet: an empty account list is valid
    bool damaged = false;   // file exists but cannot be decrypted or parsed
    std::string error;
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
    static std::filesystem::path defaultPath(std::string& error);

private:
    std::filesystem::path file_;
};
} // namespace scanner::account
