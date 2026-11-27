#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>

namespace scanner::text {
inline std::int64_t nowSeconds() {
    return static_cast<std::int64_t>(std::time(nullptr));
}

inline bool isDigits(std::string_view value, std::size_t maxLength = 64) {
    if (value.empty() || value.size() > maxLength) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

inline bool isSafeToken(std::string_view value, std::size_t maxLength = 4096) {
    if (value.empty() || value.size() > maxLength) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == '=';
    });
}

// Credentials are kept as opaque printable ASCII. This rejects whitespace and
// control characters (which would break a header or log line) without guessing
// the current token alphabet.
inline bool isPrintableSecret(std::string_view value, std::size_t maxLength = 4096) {
    if (value.empty() || value.size() > maxLength) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return c >= 0x21 && c <= 0x7e;
    });
}

// Strips control characters and length-limits text that came from the network or
// another process before it is shown in logs or the UI.
inline std::string sanitize(std::string_view value, std::size_t maxLength = 200) {
    std::string out;
    out.reserve(std::min(value.size(), maxLength));
    for (char raw : value) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (c < 0x20 || c == 0x7f) continue;
        out.push_back(raw);
        if (out.size() == maxLength) break;
    }
    return out;
}

// Account identifiers are personal data: show only a short confirming prefix.
inline std::string maskUid(std::string_view uid) {
    if (uid.size() >= 6) return std::string(uid.substr(0, 3)) + "***" + std::string(uid.substr(uid.size() - 2));
    if (uid.empty()) return "未知账号";
    return std::string(uid.size(), '*');
}

inline std::string trim(std::string_view value, std::size_t maxLength = 4096) {
    std::size_t begin = 0, end = std::min(value.size(), maxLength);
    while (begin < end && std::isspace(static_cast<unsigned char>(value[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return std::string(value.substr(begin, end - begin));
}
} // namespace scanner::text
