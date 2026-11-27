#pragma once
// Minimal JSON field extraction for the diagnostic console tools.
//
// The desktop app parses server responses with QJsonDocument; these tools link
// without Qt, so they use this helper instead. It must decode every standard
// JSON string escape, including \uXXXX to UTF-8, because the qrcode/fetch
// response escapes the '&' between URL parameters as "\u0026" (observed
// 2026-11-27). A naive "skip the backslash" extractor turns that into the
// literal text "u0026", which silently corrupts the QR content.
//
// BMP code points only; surrogate pairs are rejected (fail closed) rather than
// combined — none of the fields these tools read contain them today.

#include <cstdlib>
#include <string>

namespace qr_json {

inline int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline void appendUtf8(unsigned code, std::string& out) {
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

// Returns "" when the key is absent or the escape sequence is malformed.
inline std::string extractString(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\":\"";
    const std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    std::string out;
    std::size_t i = pos + needle.size();
    while (i < json.size()) {
        const char c = json[i];
        if (c == '"') return out;
        if (c != '\\') {
            out.push_back(c);
            ++i;
            continue;
        }
        if (i + 1 >= json.size()) return {};
        const char escape = json[i + 1];
        ++i;
        switch (escape) {
            case '"': out.push_back('"'); ++i; break;
            case '\\': out.push_back('\\'); ++i; break;
            case '/': out.push_back('/'); ++i; break;
            case 'b': out.push_back('\b'); ++i; break;
            case 'f': out.push_back('\f'); ++i; break;
            case 'n': out.push_back('\n'); ++i; break;
            case 'r': out.push_back('\r'); ++i; break;
            case 't': out.push_back('\t'); ++i; break;
            case 'u': {
                if (i + 5 > json.size()) return {};
                unsigned code = 0;
                for (int k = 1; k <= 4; ++k) {
                    const int value = hexValue(json[i + k]);
                    if (value < 0) return {};
                    code = (code << 4) | static_cast<unsigned>(value);
                }
                if (code >= 0xD800 && code <= 0xDFFF) return {}; // surrogate: fail closed
                appendUtf8(code, out);
                i += 5;
                break;
            }
            default: return {}; // unknown escape: fail closed
        }
    }
    return {};
}

inline long long extractInt(const std::string& json, const std::string& key, long long fallback) {
    const std::string needle = "\"" + key + "\":";
    const std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return fallback;
    return std::strtoll(json.c_str() + pos + needle.size(), nullptr, 10);
}

} // namespace qr_json
