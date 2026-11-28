// RSA 加密的端到端测试：测试内用 CNG 现场生成 1024-bit 密钥对，
// 从公钥 blob 组装 SPKI DER/PEM（真实 PEM 解析路径），加密后用私钥解密回环比对。
// 另覆盖：非法 PEM、超长明文两条 fail-closed 路径。
#include "bilibili/rsa.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

#include <QByteArray>

#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

#define CHECK(x)                                                                          \
    do {                                                                                  \
        if (!(x)) {                                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

struct AlgorithmGuard {
    BCRYPT_ALG_HANDLE handle = nullptr;
    ~AlgorithmGuard() {
        if (handle) BCryptCloseAlgorithmProvider(handle, 0);
    }
};

struct KeyGuard {
    BCRYPT_KEY_HANDLE handle = nullptr;
    ~KeyGuard() {
        if (handle) BCryptDestroyKey(handle);
    }
};

std::vector<unsigned char> exportBlob(BCRYPT_KEY_HANDLE key, const wchar_t* blobType) {
    DWORD size = 0;
    CHECK(BCryptExportKey(key, nullptr, blobType, nullptr, 0, &size, 0) >= 0);
    std::vector<unsigned char> blob(size);
    CHECK(BCryptExportKey(key, nullptr, blobType, blob.data(), size, &size, 0) >= 0);
    blob.resize(size);
    return blob;
}

std::vector<unsigned char> tlv(unsigned char tag, const std::vector<unsigned char>& value) {
    std::vector<unsigned char> out{tag};
    if (value.size() < 0x80) {
        out.push_back(static_cast<unsigned char>(value.size()));
    } else if (value.size() <= 0xff) {
        out.push_back(0x81);
        out.push_back(static_cast<unsigned char>(value.size()));
    } else {
        out.push_back(0x82);
        out.push_back(static_cast<unsigned char>(value.size() >> 8));
        out.push_back(static_cast<unsigned char>(value.size() & 0xff));
    }
    out.insert(out.end(), value.begin(), value.end());
    return out;
}

std::vector<unsigned char> integer(const unsigned char* data, std::size_t size) {
    std::vector<unsigned char> value(data, data + size);
    if (!value.empty() && value[0] >= 0x80) value.insert(value.begin(), 0x00); // 正数符号位
    return tlv(0x02, value);
}

// 公钥 blob → SPKI DER → PEM（SubjectPublicKeyInfo, rsaEncryption）。
std::string buildPemFromPublicBlob(const std::vector<unsigned char>& publicBlob) {
    // 头部：magic(4) bitlen(4) pubexpLen(4) modulusLen(4)
    const unsigned long* header = reinterpret_cast<const unsigned long*>(publicBlob.data());
    const unsigned char* exponent = publicBlob.data() + 24; // 6 ULONG 头（含两个 prime 长度）
    const unsigned char* modulus = exponent + header[2];
    CHECK(header[0] == 0x31415352); // "RSA1"

    const std::vector<unsigned char> oid{0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01};
    std::vector<unsigned char> algorithmContent = tlv(0x06, oid); // OID rsaEncryption
    algorithmContent.push_back(0x05);
    algorithmContent.push_back(0x00); // NULL 参数（必须算进 SEQ 长度）
    const std::vector<unsigned char> algorithmSequence = tlv(0x30, algorithmContent);

    std::vector<unsigned char> keyContent = integer(modulus, header[3]) /* n */;
    const std::vector<unsigned char> exponentInteger = integer(exponent, header[2]);
    keyContent.insert(keyContent.end(), exponentInteger.begin(), exponentInteger.end());
    const std::vector<unsigned char> keySequence = tlv(0x30, keyContent);

    std::vector<unsigned char> bitstring{0x00}; // unused bits
    bitstring.insert(bitstring.end(), keySequence.begin(), keySequence.end());
    // SEQ { algorithmSequence, BITSTRING }
    std::vector<unsigned char> inner;
    inner.insert(inner.end(), algorithmSequence.begin(), algorithmSequence.end());
    const std::vector<unsigned char> bits = tlv(0x03, bitstring);
    inner.insert(inner.end(), bits.begin(), bits.end());
    const std::vector<unsigned char> der = tlv(0x30, inner);

    const QByteArray base64 =
        QByteArray(reinterpret_cast<const char*>(der.data()), static_cast<int>(der.size()))
            .toBase64();
    std::string pem = "-----BEGIN PUBLIC KEY-----\n";
    for (int i = 0; i < base64.size(); i += 64) {
        pem += base64.mid(i, 64).toStdString();
        pem += '\n';
    }
    pem += "-----END PUBLIC KEY-----\n";
    return pem;
}

} // namespace

int main() {
    AlgorithmGuard alg;
    CHECK(BCryptOpenAlgorithmProvider(&alg.handle, BCRYPT_RSA_ALGORITHM, MS_PRIMITIVE_PROVIDER,
                                      0) >= 0);
    KeyGuard keyPair;
    CHECK(BCryptGenerateKeyPair(alg.handle, &keyPair.handle, 1024, 0) >= 0);
    CHECK(BCryptFinalizeKeyPair(keyPair.handle, 0) >= 0);

    const auto publicBlob = exportBlob(keyPair.handle, BCRYPT_RSAPUBLIC_BLOB);
    const auto privateBlob = exportBlob(keyPair.handle, BCRYPT_RSAPRIVATE_BLOB);
    const std::string pem = buildPemFromPublicBlob(publicBlob);
    CHECK(pem.find("-----BEGIN PUBLIC KEY-----") != std::string::npos);

    // 加密 → base64 → 128 字节密文（1024-bit）。
    const std::string message = "hash-1" "password-test";
    const auto encrypted = scanner::bilibili::rsaEncryptBase64(message, pem);
    CHECK(encrypted.ok());
    const QByteArray cipherBytes =
        QByteArray::fromBase64(QByteArray::fromStdString(encrypted.base64));
    CHECK(cipherBytes.size() == 128);

    // 私钥解密回环：明文一致。
    KeyGuard privateKey;
    CHECK(BCryptImportKeyPair(alg.handle, nullptr, BCRYPT_RSAPRIVATE_BLOB, &privateKey.handle,
                              const_cast<unsigned char*>(privateBlob.data()),
                              static_cast<unsigned long>(privateBlob.size()), 0) >= 0);
    std::vector<unsigned char> cipherVec(cipherBytes.begin(), cipherBytes.end());
    std::vector<unsigned char> plain(cipherVec.size());
    unsigned long plainSize = 0;
    CHECK(BCryptDecrypt(privateKey.handle, cipherVec.data(),
                        static_cast<unsigned long>(cipherVec.size()), nullptr, nullptr, 0,
                        plain.data(), static_cast<unsigned long>(plain.size()), &plainSize,
                        BCRYPT_PAD_PKCS1) >= 0);
    plain.resize(plainSize);
    const std::string decrypted(plain.begin(), plain.end());
    CHECK(decrypted == message);

    // 非法 PEM → fail-closed。
    const auto bad = scanner::bilibili::rsaEncryptBase64("x", "not-a-pem");
    CHECK(!bad.ok());
    CHECK(bad.error.find("公钥") != std::string::npos);

    // 超长明文（1024-bit 容量 117 字节）→ fail-closed。
    const auto tooLong =
        scanner::bilibili::rsaEncryptBase64(std::string(200, 'x'), pem);
    CHECK(!tooLong.ok());
    CHECK(tooLong.error.find("密码过长") != std::string::npos);

    std::cout << "bilibili_rsa_tests passed\n";
    return 0;
}
