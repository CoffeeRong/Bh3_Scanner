#pragma once
#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scanner::net {
constexpr char kHexDigits[] = "0123456789ABCDEF";

// RFC 3986 percent-encoding for query values. Everything outside the unreserved
// set is encoded, which is safe for tokens that contain '=', '+', '/' or '&'.
inline std::string percentEncode(std::string_view value) {
    std::string out;
    out.reserve(value.size() * 3);
    for (char raw : value) {
        const unsigned char c = static_cast<unsigned char>(raw);
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHexDigits[c >> 4]);
            out.push_back(kHexDigits[c & 0x0f]);
        }
    }
    return out;
}

inline int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Strict percent-decoding. Returns nullopt on malformed escapes or on control
// characters, so a hostile URL cannot smuggle them into a request.
inline std::optional<std::string> percentDecode(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(value[i]);
        if (c == '%') {
            if (i + 2 >= value.size()) return std::nullopt;
            const int hi = hexDigit(value[i + 1]);
            const int lo = hexDigit(value[i + 2]);
            if (hi < 0 || lo < 0) return std::nullopt;
            c = static_cast<unsigned char>((hi << 4) | lo);
            i += 2;
        }
        if (c < 0x20 || c == 0x7f) return std::nullopt;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

inline std::string queryEscape(std::string_view value) { return percentEncode(value); }

// Reads the first value of `key` from a query string (without the leading '?').
inline std::optional<std::string> queryValue(std::string_view query, std::string_view key) {
    std::size_t start = 0;
    while (start <= query.size()) {
        const std::size_t amp = query.find('&', start);
        const auto item = query.substr(start, amp == std::string_view::npos ? std::string_view::npos : amp - start);
        const std::size_t eq = item.find('=');
        if (eq != std::string_view::npos) {
            const auto name = percentDecode(item.substr(0, eq));
            if (name && *name == key) return percentDecode(item.substr(eq + 1));
        }
        if (amp == std::string_view::npos) break;
        start = amp + 1;
    }
    return std::nullopt;
}

struct UrlParts {
    std::string scheme;
    std::string host;
    std::string path;   // starts with '/'
    std::string query;  // without '?'
};

// Minimal, strict URL splitter for the fixed API hosts used by this program.
inline std::optional<UrlParts> parseUrl(std::string_view url) {
    if (url.size() > 4096) return std::nullopt;
    const auto schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos) return std::nullopt;
    UrlParts parts;
    parts.scheme = std::string(url.substr(0, schemeEnd));
    for (char& c : parts.scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (parts.scheme != "https" && parts.scheme != "http") return std::nullopt;
    std::string_view rest = url.substr(schemeEnd + 3);
    const auto slash = rest.find('/');
    if (slash == std::string_view::npos) return std::nullopt;
    parts.host = std::string(rest.substr(0, slash));
    rest.remove_prefix(slash);
    // RFC 3986: the fragment ('#...') belongs to the client, never to the
    // request target — the passport QR URLs end in "#/login/qr".
    const auto hash = rest.find('#');
    if (hash != std::string_view::npos) rest = rest.substr(0, hash);
    const auto question = rest.find('?');
    if (question == std::string_view::npos) {
        parts.path = std::string(rest);
    } else {
        parts.path = std::string(rest.substr(0, question));
        parts.query = std::string(rest.substr(question + 1));
    }
    if (parts.host.empty() || parts.path.empty()) return std::nullopt;
    return parts;
}
} // namespace scanner::net
