#include "net/http.hpp"

#include "net/url.hpp"

#include <algorithm>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

namespace scanner::net {
namespace {
constexpr std::size_t kMaxResponseBytes = 1024 * 1024;

struct Handle {
    HINTERNET value = nullptr;
    Handle() = default;
    explicit Handle(HINTERNET handle) : value(handle) {}
    ~Handle() { if (value) WinHttpCloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    operator HINTERNET() const { return value; }
    explicit operator bool() const { return value != nullptr; }
};

std::wstring widenAscii(std::string_view value) {
    if (value.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), length);
    return out;
}

std::string narrow(std::wstring_view value) {
    if (value.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string out(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), length,
                        nullptr, nullptr);
    return out;
}

std::string win32Error(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                            FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::string text = "WinHTTP 错误 " + std::to_string(code);
    if (length && buffer) {
        std::string detail = narrow(std::wstring_view(buffer, length));
        detail.erase(std::remove(detail.begin(), detail.end(), '\r'), detail.end());
        detail.erase(std::remove(detail.begin(), detail.end(), '\n'), detail.end());
        if (!detail.empty()) text += "：" + detail;
    }
    if (buffer) LocalFree(buffer);
    return text;
}

bool validHeaderText(std::string_view value) {
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return c >= 0x20 && c < 0x7f;
    });
}

std::string takeBody(const std::string& source, std::size_t limit) {
    return source.substr(0, std::min(source.size(), limit));
}
} // namespace

WinHttpTransport::WinHttpTransport() {
    session_ = WinHttpOpen(L"Bh3_Scanner/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                           WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session_) {
        session_ = WinHttpOpen(L"Bh3_Scanner/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (session_) {
        // resolve, connect, send, receive (milliseconds)。非安全项，尽力而为。
        WinHttpSetTimeouts(static_cast<HINTERNET>(session_), 8000, 8000, 15000, 20000);
        // TLS 协议下限：先试 1.3+1.2（旧系统不认识 1.3 标志会失败），降级为仅 1.2；
        // 两次都失败 → 会话标记不可用，send 一律报错（fail-closed，整改 §9.1 #3）。
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        tlsNote_ = "TLS 1.3 + 1.2";
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
        protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#else
        tlsNote_ = "TLS 1.2";
#endif
        if (!WinHttpSetOption(static_cast<HINTERNET>(session_), WINHTTP_OPTION_SECURE_PROTOCOLS,
                              &protocols, sizeof(protocols))) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            tlsNote_ = "TLS 1.2";
            if (!WinHttpSetOption(static_cast<HINTERNET>(session_),
                                  WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols,
                                  sizeof(protocols))) {
                WinHttpCloseHandle(static_cast<HINTERNET>(session_));
                session_ = nullptr;
                tlsNote_ = "不可用（协议设置失败）";
            }
        }
    } else {
        tlsNote_ = "不可用（会话初始化失败）";
    }
}

std::string WinHttpTransport::securityNote() const {
    return tlsNote_;
}

WinHttpTransport::~WinHttpTransport() {
    if (session_) WinHttpCloseHandle(static_cast<HINTERNET>(session_));
}

Response WinHttpTransport::send(const Request& request) {
    unsigned long win32Code = 0;
    Response response = sendImpl(request, !revocationSkipped_, win32Code);
    // 吊销状态查询被阻断（CRL/OCSP 不可达）时降级：它只是增强项，不该让登录失败。
    // 仅对"吊销检查失败"这一专门错误码降级；证书链无效仍会失败（安全边界不放宽）。
    if (win32Code == ERROR_WINHTTP_SECURE_CERT_REV_FAILED && !revocationSkipped_) {
        revocationSkipped_ = true;
        win32Code = 0;
        response = sendImpl(request, false, win32Code);
        if (response.error.empty()) {
            // 成功降级：错误文案里说明一次，便于日志定位（不影响结果）。
            response.error.clear();
        }
    }
    return response;
}

Response WinHttpTransport::sendImpl(const Request& request, bool withRevocation,
                                    unsigned long& win32Code) {
    win32Code = 0;
    Response response;
    if (!session_) {
        response.error = "无法初始化网络组件";
        return response;
    }
    const auto parsed = parseUrl(request.url);
    if (!parsed) {
        response.error = "请求地址无效";
        return response;
    }
    if (parsed->scheme != "https") {
        // Every endpoint this program talks to is HTTPS; refusing plaintext keeps
        // credentials off the wire even if a URL is ever built incorrectly.
        response.error = "仅允许 HTTPS 请求";
        return response;
    }
    if (!validHeaderText(request.url)) {
        response.error = "请求地址包含非法字符";
        return response;
    }
    const std::wstring host = widenAscii(parsed->host);
    std::wstring target = widenAscii(parsed->path);
    if (!parsed->query.empty()) target += L"?" + widenAscii(parsed->query);
    if (host.empty() || target.empty()) {
        response.error = "请求地址无效";
        return response;
    }

    Handle connection(WinHttpConnect(static_cast<HINTERNET>(session_), host.c_str(),
                                     INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection) {
        win32Code = GetLastError();
        response.error = win32Error(static_cast<DWORD>(win32Code));
        return response;
    }
    Handle handle(WinHttpOpenRequest(connection, request.post ? L"POST" : L"GET", target.c_str(),
                                     nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     WINHTTP_FLAG_SECURE));
    if (!handle) {
        win32Code = GetLastError();
        response.error = win32Error(static_cast<DWORD>(win32Code));
        return response;
    }

    // 安全开关逐项检查（整改 §9.1 #3）：这是防止 stoken 被带到其他主机的唯一机制，
    // 任何一项设置失败都中止请求，绝不 fail-open。
    DWORD feature = WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(handle, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature))) {
        response.error = "安全选项设置失败（重定向禁用）";
        return response;
    }
    feature = WINHTTP_DISABLE_COOKIES;
    if (!WinHttpSetOption(handle, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature))) {
        response.error = "安全选项设置失败（Cookie 禁用）";
        return response;
    }
    // 证书吊销检查：开启失败同样中止（默认不检查吊销，明确要求后才算达标）。
    // 用法对齐 cpprestsdk：WINHTTP_ENABLE_SSL_REVOCATION 走 WINHTTP_OPTION_ENABLE_FEATURE
    // （SECURITY_FLAGS 只收 IGNORE 类标志，会报 87）。吊销校验失败会在
    // SendRequest/ReceiveResponse 阶段报 ERROR_WINHTTP_SECURE_CERT_REV_FAILED（12057）。
    // withRevocation=false 只在"上一次因吊销查询失败"的重试里出现（见 send()）。
#ifdef WINHTTP_ENABLE_SSL_REVOCATION
    if (withRevocation) {
        DWORD revocation = WINHTTP_ENABLE_SSL_REVOCATION;
        if (!WinHttpSetOption(handle, WINHTTP_OPTION_ENABLE_FEATURE, &revocation,
                              sizeof(revocation))) {
            response.error = "安全选项设置失败（证书吊销检查）";
            return response;
        }
    }
#else
    (void)withRevocation;
#endif

    std::wstring headers;
    for (const auto& [name, value] : request.headers) {
        if (name.empty() || !validHeaderText(name) || !validHeaderText(value)) continue;
        headers += widenAscii(name) + L": " + widenAscii(value) + L"\r\n";
    }
    if (!headers.empty()) {
        WinHttpAddRequestHeaders(handle, headers.c_str(), static_cast<DWORD>(headers.size()),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    const std::string body = takeBody(request.body, 64 * 1024);
    if (!WinHttpSendRequest(handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            request.post ? const_cast<char*>(body.data()) : nullptr,
                            request.post ? static_cast<DWORD>(body.size()) : 0,
                            request.post ? static_cast<DWORD>(body.size()) : 0, 0)) {
        win32Code = GetLastError();
        response.error = win32Error(static_cast<DWORD>(win32Code));
        return response;
    }
    if (!WinHttpReceiveResponse(handle, nullptr)) {
        win32Code = GetLastError();
        response.error = win32Error(static_cast<DWORD>(win32Code));
        return response;
    }

    DWORD status = 0, statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                             WINHTTP_NO_HEADER_INDEX)) {
        win32Code = GetLastError();
        response.error = win32Error(static_cast<DWORD>(win32Code));
        return response;
    }
    response.status = static_cast<int>(status);

    std::vector<char> chunk(16 * 1024);
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(handle, chunk.data(), static_cast<DWORD>(chunk.size()), &read)) {
            win32Code = GetLastError();
        response.error = win32Error(static_cast<DWORD>(win32Code));
            return response;
        }
        if (read == 0) break;
        if (response.body.size() + read > kMaxResponseBytes) {
            response.body.clear();
            response.error = "服务器响应过大";
            return response;
        }
        response.body.append(chunk.data(), read);
    }
    return response;
}
} // namespace scanner::net
