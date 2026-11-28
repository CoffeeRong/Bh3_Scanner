#include "bilibili/rsa.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>

#include <QByteArray>

#include <algorithm>
#include <string>
#include <vector>

namespace scanner::bilibili {
namespace {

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

struct LocalBufferGuard {
    void* data = nullptr;
    ~LocalBufferGuard() {
        if (data) LocalFree(data);
    }
};

// 语义化长度字段解析：短格式或 0x81/0x82 长格式。返回读取的字节数，失败返回 0。
std::size_t readDerLength(const unsigned char* data, std::size_t size, std::size_t& out) {
    if (size == 0) return 0;
    const unsigned char first = data[0];
    if (first < 0x80) {
        out = first;
        return 1;
    }
    const std::size_t count = first & 0x7f;
    if (count == 0 || count > 4 || size < 1 + count) return 0;
    out = 0;
    for (std::size_t i = 1; i <= count; ++i) out = (out << 8) | data[i];
    return 1 + count;
}

struct DerNode {
    unsigned char tag = 0;
    const unsigned char* value = nullptr;
    std::size_t size = 0;
};

bool readDerNode(const unsigned char* data, std::size_t size, DerNode& node,
                 std::size_t& consumed) {
    if (size < 2) return false;
    node.tag = data[0];
    std::size_t length = 0;
    const std::size_t lengthBytes = readDerLength(data + 1, size - 1, length);
    if (lengthBytes == 0 || 1 + lengthBytes + length > size) return false;
    node.value = data + 1 + lengthBytes;
    node.size = length;
    consumed = 1 + lengthBytes + length;
    return true;
}

// 从 SubjectPublicKey 位串内容（SEQ { INTEGER n, INTEGER e }）取模数与指数。
// 位串字节由 CryptDecodeObjectEx 给出（unused-bits 字节已剥离），形状可信，
// 这里只做 SEQ 头 + 两段 INTEGER 的最简走读。
bool decodeRsaPublic(const unsigned char* data, std::size_t size,
                     std::vector<unsigned char>& modulus,
                     std::vector<unsigned char>& exponent) {
    DerNode sequence;
    std::size_t used = 0;
    if (!readDerNode(data, size, sequence, used) || sequence.tag != 0x30) return false;

    DerNode modulusNode;
    if (!readDerNode(sequence.value, sequence.size, modulusNode, used) ||
        modulusNode.tag != 0x02)
        return false;
    DerNode exponentNode;
    std::size_t exponentUsed = 0;
    if (!readDerNode(sequence.value + used, sequence.size - used, exponentNode, exponentUsed) ||
        exponentNode.tag != 0x02)
        return false;

    const unsigned char* modulusBytes = modulusNode.value;
    std::size_t modulusSize = modulusNode.size;
    if (modulusSize > 1 && modulusBytes[0] == 0x00) { // 正数符号填充不算模数本体
        ++modulusBytes;
        --modulusSize;
    }
    modulus.assign(modulusBytes, modulusBytes + modulusSize);
    exponent.assign(exponentNode.value, exponentNode.value + exponentNode.size);
    return !modulus.empty() && !exponent.empty();
}

constexpr unsigned long kRsaPublicMagic = 0x31415352; // "RSA1"
// BCRYPT_RSAKEY_BLOB 共 6 个 ULONG（含 cbPrime1/cbPrime2，公钥 blob 中为 0）：
// Magic / BitLength / cbPublicExp / cbModulus / cbPrime1 / cbPrime2。
constexpr std::size_t kRsaKeyBlobHeaderBytes = sizeof(unsigned long) * 6;

} // namespace

RsaResult rsaEncryptBase64(std::string_view message, std::string_view pemPublicKey) {
    RsaResult result;

    // PEM → DER：CryptStringToBinary 自动识别 BEGIN/END 头。
    std::string pem(pemPublicKey);
    DWORD derSize = 0;
    if (!CryptStringToBinaryA(pem.c_str(), 0, CRYPT_STRING_BASE64HEADER, nullptr, &derSize,
                              nullptr, nullptr) ||
        derSize == 0) {
        result.error = "公钥格式不受支持";
        return result;
    }
    std::vector<unsigned char> der(derSize);
    if (!CryptStringToBinaryA(pem.c_str(), 0, CRYPT_STRING_BASE64HEADER, der.data(), &derSize,
                              nullptr, nullptr)) {
        result.error = "公钥格式不受支持";
        return result;
    }

    // SPKI → CERT_PUBLIC_KEY_INFO（系统解码，覆盖 OID/位串的所有合法形态）。
    LocalBufferGuard infoGuard;
    DWORD infoSize = 0;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, X509_PUBLIC_KEY_INFO, der.data(), derSize,
                             CRYPT_DECODE_ALLOC_FLAG, nullptr, &infoGuard.data, &infoSize)) {
        result.error = "公钥格式不受支持";
        return result;
    }
    const auto* info = static_cast<const CERT_PUBLIC_KEY_INFO*>(infoGuard.data);
    const CRYPT_BIT_BLOB& bits = info->PublicKey;
    // 位串内容即 PKCS#1 RSAPublicKey（SEQ { INTEGER n, INTEGER e }）；
    // 个别实现会保留 unused-bits 字节，这里按首字节是否为 0x30 自适应。
    const unsigned char* keyDer = bits.pbData;
    DWORD keyDerSize = bits.cbData;
    if (keyDerSize >= 1 && keyDer[0] != 0x30) {
        ++keyDer;
        --keyDerSize;
    }

    std::vector<unsigned char> modulus, exponent;
    if (!decodeRsaPublic(keyDer, keyDerSize, modulus, exponent)) {
        result.error = "公钥格式不受支持";
        return result;
    }
    const std::size_t keyBytes = modulus.size();
    // PKCS#1 v1.5 开销 11 字节；超容量按 fail-closed 报错（提示先缩短密码）。
    if (message.size() + 11 > keyBytes) {
        result.error = "密码过长，无法加密";
        return result;
    }

    // CNG 公钥 blob：24 字节头 + exp + modulus（cbPrime1/cbPrime2 两个字段占位为 0）。
    std::vector<unsigned char> blob(kRsaKeyBlobHeaderBytes + exponent.size() + modulus.size());
    unsigned long* header = reinterpret_cast<unsigned long*>(blob.data());
    header[0] = kRsaPublicMagic;
    header[1] = static_cast<unsigned long>(keyBytes * 8);
    header[2] = static_cast<unsigned long>(exponent.size());
    header[3] = static_cast<unsigned long>(modulus.size());
    header[4] = 0;
    header[5] = 0;
    std::copy(exponent.begin(), exponent.end(), blob.begin() + kRsaKeyBlobHeaderBytes);
    std::copy(modulus.begin(), modulus.end(),
              blob.begin() + kRsaKeyBlobHeaderBytes + exponent.size());

    AlgorithmGuard alg;
    if (BCryptOpenAlgorithmProvider(&alg.handle, BCRYPT_RSA_ALGORITHM, MS_PRIMITIVE_PROVIDER,
                                    0) < 0) {
        result.error = "加密组件初始化失败";
        return result;
    }
    KeyGuard key;
    const NTSTATUS importStatus =
        BCryptImportKeyPair(alg.handle, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key.handle,
                            blob.data(), static_cast<unsigned long>(blob.size()), 0);
    if (importStatus < 0) {
        result.error = "公钥格式不受支持";
        return result;
    }

    const std::vector<unsigned char> plain(message.begin(), message.end());
    DWORD cipherSize = 0;
    if (BCryptEncrypt(key.handle, const_cast<PUCHAR>(plain.data()),
                      static_cast<unsigned long>(plain.size()), nullptr, nullptr, 0, nullptr, 0,
                      &cipherSize, BCRYPT_PAD_PKCS1) < 0) {
        result.error = "加密失败";
        return result;
    }
    std::vector<unsigned char> cipher(cipherSize);
    if (BCryptEncrypt(key.handle, const_cast<PUCHAR>(plain.data()),
                      static_cast<unsigned long>(plain.size()), nullptr, nullptr, 0,
                      cipher.data(), cipherSize, &cipherSize, BCRYPT_PAD_PKCS1) < 0) {
        result.error = "加密失败";
        return result;
    }
    result.base64 = QByteArray(reinterpret_cast<const char*>(cipher.data()),
                               static_cast<int>(cipherSize))
                        .toBase64()
                        .toStdString();
    return result;
}

} // namespace scanner::bilibili
