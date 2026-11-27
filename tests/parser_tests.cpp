#include "qr_parser.hpp"
#include <cassert>
#include <string>
#include <iostream>
using namespace scanner;
int main() {
    const std::string base = "https://user.mihoyo.com/qr_code_in_game.html?";
    const std::string ticket = "0123456789abcdef01234567"; // fabricated test value
    auto qr = [&](const std::string& app, const std::string& biz) {
        return base + "app_id=" + app + "&app_name=%E5%8E%9F%E7%A5%9E&bbs=true&biz_key=" + biz + "&expire=2000000000&ticket=" + ticket;
    };
    auto bh = parseQr(qr("1", "bh3_cn"), 1900000000);
    assert(bh && bh->game == Game::Honkai3 && bh->ticket == ticket);
    assert(parseQr(qr("4", "hk4e_cn"), 1900000000)->game == Game::Genshin);
    assert(parseQr(qr("8", "hkrpg_cn"), 1900000000)->game == Game::StarRail);
    assert(parseQr(qr("12", "nap_cn"), 1900000000)->game == Game::Zenless);
    assert(!parseQr(qr("1", "hk4e_cn"), 1900000000));
    assert(!parseQr(qr("1", "bh3_cn"), 2000000000));
    assert(!parseQr(qr("1", "bh3_cn") + "&ticket=" + ticket, 1900000000));
    assert(!parseQr(qr("1", "bh3_cn") + "#fragment", 1900000000));
    assert(!parseQr(qr("1", "bh3_cn") + "&other=%GG", 1900000000));
    assert(!parseQr("https://user.mihoyo.com.evil/qr_code_in_game.html?app_id=1", 0));
    assert(!parseQr("https://user.mihoyo.com@evil.example/qr_code_in_game.html?app_id=1", 0));
    assert(!parseQr(base + "app_id=1&biz_key=bh3_cn&expire=2000000000&ticket=abc", 0));
    assert(!parseQr(base + "app_id=1&biz_key=bh3_cn&expire=9999999999999999999999&ticket=" + ticket, 0));
    assert(parseQr(base + "ticket=" + ticket + "&expire=2000000000&biz_key=bh3%5Fcn&app_id=1", 0));
    assert(!parseQr(base + "ticket=" + ticket + "&expire=2000000000&biz_key=bh3_cn&app_id=1&", 0));
    std::cout << "Parser tests passed\n";
}
