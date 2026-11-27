#pragma once
#ifndef _WIN32
#error "DPAPI is only available on Windows"
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

namespace scanner {
struct DpapiResult {
    std::vector<unsigned char> bytes;
    DWORD error = ERROR_SUCCESS;
    explicit operator bool() const noexcept { return error == ERROR_SUCCESS; }
};
// Clears the DPAPI-allocated result before LocalFree, including on exceptions.
struct DpapiBuffer {
    DATA_BLOB blob{};
    ~DpapiBuffer() {
        if (blob.pbData) {
            SecureZeroMemory(blob.pbData, blob.cbData);
            LocalFree(blob.pbData);
        }
    }
    DpapiBuffer() = default;
    DpapiBuffer(const DpapiBuffer&) = delete;
    DpapiBuffer& operator=(const DpapiBuffer&) = delete;
};
inline void clearSensitive(std::vector<unsigned char>& bytes) noexcept {
    if (!bytes.empty()) SecureZeroMemory(bytes.data(), bytes.size());
    bytes.clear();
}
inline DpapiResult transformDpapi(std::span<const unsigned char> bytes, bool encrypt) {
    if (bytes.empty() || bytes.size() > (std::numeric_limits<DWORD>::max)())
        return {{}, ERROR_INVALID_PARAMETER};
    DATA_BLOB input{static_cast<DWORD>(bytes.size()), const_cast<BYTE*>(bytes.data())};
    DpapiBuffer output;
    // No machine-wide flag: protected data is tied to the current user context.
    BOOL ok = encrypt
        ? CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output.blob)
        : CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output.blob);
    if (!ok) return {{}, GetLastError()};
    if (!output.blob.pbData || !output.blob.cbData) return {{}, ERROR_INVALID_DATA};
    return {std::vector<unsigned char>(output.blob.pbData, output.blob.pbData + output.blob.cbData), ERROR_SUCCESS};
}
inline DpapiResult protectForCurrentUser(std::span<const unsigned char> bytes) { return transformDpapi(bytes, true); }
inline DpapiResult unprotectForCurrentUser(std::span<const unsigned char> bytes) { return transformDpapi(bytes, false); }
}
