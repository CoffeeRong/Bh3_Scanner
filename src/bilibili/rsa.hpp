#pragma once
// B 站登录密码的 RSA 加密（PKCS#1 v1.5）：明文 = rsa.hash + 密码，密文 Base64。
// 公钥来自 E5a /api/client/rsa 响应（PEM）。纯加密函数：无 I/O、无时钟。
// 上游参考 BBH3ScanLaunch utils/rsacr.py（load_pem_public_key + PKCS1v15 + Base64）。
#include <string>
#include <string_view>

namespace scanner::bilibili {

struct RsaResult {
    std::string base64; // 密文；ok() 为 false 时为空
    std::string error;  // 中文可行动文案（不含密码/密钥内容）

    bool ok() const { return !base64.empty(); }
};

// message = rsa.hash + password（由调用方拼接）；超过密钥容量（PKCS#1 v1.5 开销 11 字节）报错。
RsaResult rsaEncryptBase64(std::string_view message, std::string_view pemPublicKey);

} // namespace scanner::bilibili
