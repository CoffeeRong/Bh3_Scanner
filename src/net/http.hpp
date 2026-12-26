#pragma once
#include <atomic>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace scanner::net {
struct Request {
    std::string url;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
    bool post = false;
};

struct Response {
    int status = 0;
    std::string body;
    std::string error; // non-empty means no usable HTTP response was received

    bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

// Injectable so the protocol layer can be tested without sockets or the network.
class Transport {
public:
    virtual ~Transport() = default;
    virtual Response send(const Request& request) = 0;
};

// WinHTTP transport with certificate validation left at its secure default,
// cookies and redirects disabled, bounded response size, and explicit timeouts.
// 安全开关（重定向/Cookie 禁用、TLS 下限、证书吊销）设置失败一律中止请求（fail-closed）。
class WinHttpTransport final : public Transport {
public:
    WinHttpTransport();
    ~WinHttpTransport() override;
    WinHttpTransport(const WinHttpTransport&) = delete;
    WinHttpTransport& operator=(const WinHttpTransport&) = delete;

    Response send(const Request& request) override;

    // 诊断用：生效的 TLS 协议集（"TLS 1.3 + 1.2" / "TLS 1.2" / "不可用…"）。
    std::string securityNote() const;
    // 诊断用：是否因吊销状态不可查而降级跳过检查（本进程内一次后永久跳过）。
    bool revocationSkipped() const { return revocationSkipped_; }

private:
    // win32Code：失败时的 WinHTTP/Win32 错误码（0 = 无）。
    Response sendImpl(const Request& request, bool withRevocation, unsigned long& win32Code);

    void* session_ = nullptr;
    std::string tlsNote_;
    // 吊销状态查询被网络阻断（ERROR_WINHTTP_SECURE_CERT_REV_FAILED）后置位：
    // 本进程内跳过吊销检查——它是尽力而为的增强，不该让核心登录不可用。
    // 证书链本身无效仍会在握手阶段失败。
    std::atomic_bool revocationSkipped_ = false;
};
} // namespace scanner::net
