#pragma once
#include <charconv>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace scanner {
enum class Game { Honkai3, Genshin, StarRail, Zenless };
struct QrPayload {
    Game game;
    std::string ticket;
    std::int64_t expiresAt;
};
inline int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
inline std::optional<std::string> queryDecode(std::string_view value) {
    std::string out; out.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(value[i]);
        if (c == '%') {
            if (i + 2 >= value.size()) return std::nullopt;
            const int hi = hexValue(value[i+1]), lo = hexValue(value[i+2]);
            if (hi < 0 || lo < 0) return std::nullopt;
            c = static_cast<unsigned char>((hi << 4) | lo); i += 2;
        } else if (c == '+') c = ' ';
        if (!c || c < 0x20 || c == 0x7f) return std::nullopt;
        out.push_back(static_cast<char>(c));
    }
    return out;
}
// Intentionally fail closed. Only the format found in the upstream test_gui
// fixtures is supported; the caller supplies wall-clock Unix time in seconds.
// Never log the input or returned ticket. Does not make network requests.
inline std::optional<QrPayload> parseQr(std::string_view url, std::int64_t nowSeconds) {
    constexpr std::string_view prefix = "https://user.mihoyo.com/qr_code_in_game.html?";
    if (url.size() > 8192 || !url.starts_with(prefix) || url.find('#') != std::string_view::npos)
        return std::nullopt;
    std::map<std::string, std::string> params;
    auto query = url.substr(prefix.size());
    while (!query.empty()) {
        const auto amp = query.find('&');
        auto item = query.substr(0, amp);
        const auto eq = item.find('=');
        if (item.empty() || eq == std::string_view::npos) return std::nullopt;
        auto key = queryDecode(item.substr(0, eq));
        auto value = queryDecode(item.substr(eq + 1));
        if (!key || !value || key->empty() || !params.emplace(std::move(*key), std::move(*value)).second)
            return std::nullopt;
        if (amp == std::string_view::npos) break;
        query.remove_prefix(amp + 1);
        if (query.empty()) return std::nullopt;
    }
    const auto app = params.find("app_id"), biz = params.find("biz_key"),
               ticket = params.find("ticket"), exp = params.find("expire");
    if (app == params.end() || biz == params.end() || ticket == params.end() || exp == params.end())
        return std::nullopt;
    Game game;
    if (app->second == "1" && biz->second == "bh3_cn") game = Game::Honkai3;
    else if (app->second == "4" && biz->second == "hk4e_cn") game = Game::Genshin;
    else if (app->second == "8" && biz->second == "hkrpg_cn") game = Game::StarRail;
    else if (app->second == "12" && biz->second == "nap_cn") game = Game::Zenless;
    else return std::nullopt;
    // The reference fixtures use 24 hex digits; a changed upstream format fails closed.
    if (ticket->second.size() != 24) return std::nullopt;
    for (char c : ticket->second) if (hexValue(c) < 0) return std::nullopt;
    std::int64_t expires = 0;
    const auto& text = exp->second;
    auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), expires);
    if (text.empty() || ec != std::errc{} || ptr != text.data() + text.size() || expires <= nowSeconds)
        return std::nullopt;
    return QrPayload{game, ticket->second, expires};
}
}
