#pragma once
#include "dpapi.hpp"
#include <bcrypt.h>
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace scanner {
namespace fs = std::filesystem;
class UniqueHandle {
public:
    explicit UniqueHandle(HANDLE h = INVALID_HANDLE_VALUE) : handle_(h) {}
    ~UniqueHandle() { close(); }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    HANDLE get() const { return handle_; }
    bool valid() const { return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr; }
    bool close() {
        if (!valid()) return true;
        HANDLE tmp = handle_; handle_ = INVALID_HANDLE_VALUE;
        return CloseHandle(tmp) != FALSE;
    }
private:
    HANDLE handle_;
};
struct VaultResult {
    DWORD error = ERROR_SUCCESS;
    explicit operator bool() const noexcept { return error == ERROR_SUCCESS; }
};
constexpr std::size_t kMaxVaultBytes = 16 * 1024 * 1024;
inline VaultResult saveEncrypted(const fs::path& path, std::span<const unsigned char> plaintext) {
    if (path.empty() || plaintext.empty() || plaintext.size() > kMaxVaultBytes) return {ERROR_INVALID_PARAMETER};
    auto cipher = protectForCurrentUser(plaintext);
    if (!cipher) return {cipher.error};
    if (cipher.bytes.size() > kMaxVaultBytes) { clearSensitive(cipher.bytes); return {ERROR_FILE_TOO_LARGE}; }
    unsigned char random[16]{};
    if (BCryptGenRandom(nullptr, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        clearSensitive(cipher.bytes); return {ERROR_GEN_FAILURE};
    }
    const wchar_t* digits = L"0123456789abcdef";
    std::wstring suffix = L".tmp-";
    for (auto b : random) { suffix += digits[b >> 4]; suffix += digits[b & 15]; }
    fs::path temp = path; temp += suffix;
    UniqueHandle file(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr));
    if (!file.valid()) { DWORD err = GetLastError(); clearSensitive(cipher.bytes); return {err}; }
    DWORD err = ERROR_SUCCESS;
    std::size_t offset = 0;
    while (offset < cipher.bytes.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(cipher.bytes.size() - offset, 1024 * 1024));
        DWORD written = 0;
        if (!WriteFile(file.get(), cipher.bytes.data() + offset, chunk, &written, nullptr)) { err = GetLastError(); break; }
        if (!written) { err = ERROR_WRITE_FAULT; break; }
        offset += written;
    }
    if (err == ERROR_SUCCESS && !FlushFileBuffers(file.get())) err = GetLastError();
    if (!file.close() && err == ERROR_SUCCESS) err = GetLastError();
    clearSensitive(cipher.bytes);
    if (err == ERROR_SUCCESS && !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) err = GetLastError();
    if (err != ERROR_SUCCESS) DeleteFileW(temp.c_str()); // best effort; temporary file contains only encrypted bytes
    return {err};
}
inline DpapiResult loadEncrypted(const fs::path& path) {
    UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.valid()) return {{}, GetLastError()};
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size)) return {{}, GetLastError()};
    if (size.QuadPart <= 0 || size.QuadPart > static_cast<LONGLONG>(kMaxVaultBytes)) return {{}, ERROR_INVALID_DATA};
    std::vector<unsigned char> cipher(static_cast<std::size_t>(size.QuadPart));
    std::size_t offset = 0;
    while (offset < cipher.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(cipher.size() - offset, 1024 * 1024));
        DWORD read = 0;
        if (!ReadFile(file.get(), cipher.data() + offset, chunk, &read, nullptr)) {
            DWORD err = GetLastError(); clearSensitive(cipher); return {{}, err};
        }
        if (!read) { clearSensitive(cipher); return {{}, ERROR_HANDLE_EOF}; }
        offset += read;
    }
    auto plain = unprotectForCurrentUser(cipher);
    clearSensitive(cipher);
    return plain; // caller must clear plaintext
}
}
