// 签名底座的固定向量测试。期望值全部由两个独立实现（PowerShell/.NET 与 Node/crypto）
// 现场计算并互证后固化，非本项目实现自证——算法实现若被改动（或 CNG 行为变化）会立刻暴露。
// 向量生成过程与裁定记录见 drafts/DESIGN_V05.md 对应章节。
#include "bilibili/sign.hpp"

#include <cassert>
#include <iostream>

using scanner::bilibili::biliFormSign;
using scanner::bilibili::comboSign;
using scanner::bilibili::Field;
using scanner::bilibili::hmacSha256Hex;
using scanner::bilibili::kComboSalt;
using scanner::bilibili::kBiliSalt;
using scanner::bilibili::md5Hex;

namespace {

// E1 verify 的真实请求形状（字段乱序给出，检验排序；值为假数据）。
constexpr Field kE1Fields[] = {
    {"device", "0000000000000000"},
    {"app_id", "1"},
    {"channel_id", "14"},
    {"data", R"({"uid":437470182,"access_key":"vector_ak"})"},
};

constexpr Field kE1SpaceFields[] = {
    {"app_id", "1"},
    {"channel_id", "14"},
    {"device", "0000000000000000"},
    {"data", R"({"uid":1,"access_key":"a b"})"},
};

// B 站表单签名的真实形状（值乱序给出；均为假数据）。
constexpr Field kBiliFields[] = {
    {"timestamp", "1667057013"},
    {"uid", "437470182"},
    {"access_key", "vector_ak"},
};

} // namespace

int main() {
    // MD5 标准向量（RFC 1321 用例）。
    assert(md5Hex("") == "d41d8cd98f00b204e9800998ecf8427e");
    assert(md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72");

    // HMAC-SHA256 跨实现互证向量（.NET HMACSHA256 与 Node crypto 双实现一致）。
    assert(hmacSha256Hex("key", "The quick brown fox jumps over the lazy dog") ==
           "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");

    // combo 签名：字段乱序 → 排序拼接 → HMAC；期望值以排序后的
    // "app_id=1&channel_id=14&data={...}&device=0000000000000000" 独立计算。
    {
        const std::string expected =
            "700fbe55b76f8e62e43a95d6bdfa82dc626e618f2450a1c2b9da690d53e514d3";
        assert(comboSign(kComboSalt, kE1Fields) == expected);
        // 顺序无关：同一组字段任意排列得到同一签名。
        constexpr Field kE1Reordered[] = {
            kE1Fields[2], kE1Fields[0], kE1Fields[3], kE1Fields[1],
        };
        assert(comboSign(kComboSalt, kE1Reordered) == expected);
    }

    // 全局去空格：值内空格按上游 replace(" ", "") 一并去除，
    // 期望值以去空格后的字符串（"a b c" → "abc"）独立计算。
    assert(comboSign(kComboSalt, kE1SpaceFields) ==
           "35a065e29675deee7dd6f5fafdbc88b85394044e28230347cefa71f1bb19f8f2");

    // B 站表单签名：值按 key 排序串联（access_key, timestamp, uid）+ 盐 → MD5。
    {
        const std::string expected = "b699d217d10fc892dd613f4d4bd746c1";
        assert(biliFormSign(kBiliSalt, kBiliFields) == expected);
        constexpr Field kBiliReordered[] = {
            kBiliFields[1], kBiliFields[2], kBiliFields[0],
        };
        assert(biliFormSign(kBiliSalt, kBiliReordered) == expected);
    }

    // 盐常量与上游公开值逐字一致（防止被意外改动破坏互通性）。
    assert(kComboSalt == "0ebc517adb1b62c6b408df153331f9aa");
    assert(kBiliSalt == "dbf8f1b4496f430b8a3c0f436a35b931");

    std::cout << "bilibili_sign_tests passed\n";
    return 0;
}
