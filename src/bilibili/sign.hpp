#pragma once
// B 服（Bilibili 渠道服）协议签名底座：纯函数、无 I/O、无时钟（时间戳由调用方注入），
// 可确定性单测（tests/bilibili_sign_tests.cpp，期望向量经 .NET 与 Node 双实现互证）。
// 两把盐均为客户端内公开多年的常量（非私钥），来源与合规说明见 drafts/DESIGN_V05.md §2.3、§9：
// - kComboSalt：崩坏3 combo SDK 公开 HMAC 签名盐（上游 bh3_login_simulation Encrypt.bh3Sign
//   与 BBH3ScanLaunch bh3Sign 逐字一致）；
// - kBiliSalt：B 站游戏 SDK 公开 appkey 盐（即 BILI_APP_KEY）。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scanner::bilibili {

inline constexpr std::string_view kComboSalt = "0ebc517adb1b62c6b408df153331f9aa";
inline constexpr std::string_view kBiliSalt = "dbf8f1b4496f430b8a3c0f436a35b931";

// 签名字段：key → 值（值必须是最终参与签名的字符串形态，任何 JSON 序列化/
// dict-repr 归一化都由调用方完成——不同端点的归一化形式不同，见 U2）。
using Field = std::pair<std::string_view, std::string_view>;

inline std::string toLowerHex(const unsigned char* data, std::size_t length) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(length * 2);
    for (std::size_t i = 0; i < length; ++i) {
        out.push_back(kHex[data[i] >> 4]);
        out.push_back(kHex[data[i] & 0x0f]);
    }
    return out;
}

namespace detail {

// RAII：算法提供者与哈希对象随作用域释放，失败路径不留句柄。
struct AlgorithmGuard {
    BCRYPT_ALG_HANDLE handle = nullptr;
    ~AlgorithmGuard() {
        if (handle) BCryptCloseAlgorithmProvider(handle, 0);
    }
};

struct HashGuard {
    BCRYPT_HASH_HANDLE handle = nullptr;
    ~HashGuard() {
        if (handle) BCryptDestroyHash(handle);
    }
};

inline std::string digestHex(const wchar_t* algorithm, bool hmac, std::string_view key,
                             std::string_view data) {
    AlgorithmGuard alg;
    const ULONG flags = hmac ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0;
    if (BCryptOpenAlgorithmProvider(&alg.handle, algorithm, MS_PRIMITIVE_PROVIDER, flags) < 0)
        return {};

    DWORD length = 0, ignored = 0;
    if (BCryptGetProperty(alg.handle, BCRYPT_OBJECT_LENGTH,
                          reinterpret_cast<PUCHAR>(&length), sizeof(length), &ignored, 0) < 0)
        return {};
    std::vector<unsigned char> object(length);

    HashGuard hash;
    // CNG 的 HMAC 密钥参数需要可写指针；输入不会被修改，这里按字节拷贝以避免 const_cast。
    const std::vector<unsigned char> keyCopy(key.begin(), key.end());
    if (BCryptCreateHash(alg.handle, &hash.handle, object.data(),
                         static_cast<ULONG>(object.size()),
                         hmac ? const_cast<PUCHAR>(keyCopy.data()) : nullptr,
                         hmac ? static_cast<ULONG>(keyCopy.size()) : 0, 0) < 0)
        return {};

    const std::vector<unsigned char> dataCopy(data.begin(), data.end());
    if (!dataCopy.empty() &&
        BCryptHashData(hash.handle, const_cast<PUCHAR>(dataCopy.data()),
                       static_cast<ULONG>(dataCopy.size()), 0) < 0)
        return {};

    if (BCryptGetProperty(alg.handle, BCRYPT_HASH_LENGTH,
                          reinterpret_cast<PUCHAR>(&length), sizeof(length), &ignored, 0) < 0)
        return {};
    std::vector<unsigned char> digest(length);
    if (BCryptFinishHash(hash.handle, digest.data(), length, 0) < 0)
        return {};
    return toLowerHex(digest.data(), digest.size());
}

} // namespace detail

inline std::string md5Hex(std::string_view data) {
    return detail::digestHex(BCRYPT_MD5_ALGORITHM, false, {}, data);
}

inline std::string hmacSha256Hex(std::string_view key, std::string_view data) {
    return detail::digestHex(BCRYPT_SHA256_ALGORITHM, true, key, data);
}

// mihoyo combo 侧签名（E1/E2/E3，上游 makeSign 等价实现）：
// 字段按 key 排序 → "k=v" 以 '&' 连接 → 去掉末尾 '&' → 全局去空格 → HMAC-SHA256。
// 调用方不得传入 "sign" 字段本身；值含空格时按上游行为连同值内空格一起去除。
inline std::string comboSign(std::string_view salt, std::span<const Field> fields) {
    std::vector<Field> sorted(fields.begin(), fields.end());
    std::sort(sorted.begin(), sorted.end(),
              [](const Field& a, const Field& b) { return a.first < b.first; });
    std::string joined;
    for (const Field& field : sorted) {
        joined += field.first;
        joined += '=';
        joined += field.second;
        joined += '&';
    }
    if (!joined.empty()) joined.pop_back();
    joined.erase(std::remove(joined.begin(), joined.end(), ' '), joined.end());
    return hmacSha256Hex(salt, joined);
}

// B 站 SDK 侧签名（E5/E6，上游 setSign 的签名部分）：
// 参数值按 key 排序直接串联 → 追加盐 → MD5。
// 注意：pwd 参与签名用的是 RSA 密文原文，percent-encode 只作用于表单体——由调用方处理。
inline std::string biliFormSign(std::string_view salt, std::span<const Field> fields) {
    std::vector<Field> sorted(fields.begin(), fields.end());
    std::sort(sorted.begin(), sorted.end(),
              [](const Field& a, const Field& b) { return a.first < b.first; });
    std::string concatenated;
    for (const Field& field : sorted) concatenated += field.second;
    concatenated += salt;
    return md5Hex(concatenated);
}

} // namespace scanner::bilibili
