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
    std::string mid;      // stoken companion id (official only)
    std::string stoken;   // secret, only ever stored DPAPI-encrypted (official only)
    std::string nickname; // optional display name
    std::string note;     // optional user note
    Channel channel = Channel::Official;
    // B 服扩展（官服账号恒为空，设计 §4.1）：access_key 是唯一长期凭据；
    // combo 会话凭据不落盘（D-3），这里只缓存非敏感的 open_id/combo_id。
    std::string accessKey;       // secret, only ever stored DPAPI-encrypted (bilibili only)
    std::string openIdCache;     // non-sensitive cache, may be empty
    std::string comboIdCache;    // non-sensitive cache, may be empty
    std::int64_t verifiedAt = 0; // 上次 verify 成功时间（诊断用，非安全判断）
    std::int64_t createdAt = 0;
    std::int64_t lastLoginAt = 0;

    std::string displayName() const {
        return nickname.empty() ? std::string("崩坏3 账号") : nickname;
    }
    std::string maskedUid() const { return text::maskUid(uid); }
};
} // namespace scanner::account
