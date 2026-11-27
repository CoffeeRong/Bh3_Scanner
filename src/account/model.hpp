#pragma once
#include "qr_parser.hpp"
#include "util/text.hpp"

#include <cstdint>
#include <string>

namespace scanner::account {
enum class Channel { Official, Bilibili };

inline const char* channelLabel(Channel channel) {
    return channel == Channel::Bilibili ? "B服" : "官服";
}

inline const char* gameLabel(Game game) {
    switch (game) {
        case Game::Honkai3: return "崩坏3";
        case Game::Genshin: return "原神";
        case Game::StarRail: return "崩坏：星穹铁道";
        case Game::Zenless: return "绝区零";
    }
    return "崩坏3";
}

struct Account {
    std::string id;       // random UUID, stable across edits
    std::string uid;      // miHoYo account id, personal data
    std::string mid;      // stoken companion id
    std::string stoken;   // secret, only ever stored DPAPI-encrypted
    std::string nickname; // optional display name
    std::string note;     // optional user note
    Channel channel = Channel::Official;
    std::int64_t createdAt = 0;
    std::int64_t lastLoginAt = 0;

    std::string displayName() const {
        return nickname.empty() ? std::string("崩坏3 账号") : nickname;
    }
    std::string maskedUid() const { return text::maskUid(uid); }
};
} // namespace scanner::account
