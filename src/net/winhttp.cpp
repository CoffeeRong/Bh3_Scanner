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
        // resolve, connect, send, receive (milliseconds)
        WinHttpSetTimeouts(static_cast<HINTERNET>(session_), 8000, 8000, 15000, 20000);
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
        protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
        WinHttpSetOption(static_cast<HINTERNET>(session_), WINHTTP_OPTION_SECURE_PROTOCOLS,
                         &protocols, sizeof(protocols));
    }
}

WinHttpTransport::~WinHttpTransport() {
    if (session_) WinHttpCloseHandle(static_cast<HINTERNET>(session_));
}

Response WinHttpTransport::send(const Request& request) {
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
        response.error = win32Error(GetLastError());
        return response;
    }
    Handle handle(WinHttpOpenRequest(connection, request.post ? L"POST" : L"GET", target.c_str(),
                                     nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     WINHTTP_FLAG_SECURE));
    if (!handle) {
        response.error = win32Error(GetLastError());
        return response;
    }

    DWORD feature = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(handle, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature));
    feature = WINHTTP_DISABLE_COOKIES;
    WinHttpSetOption(handle, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature));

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
        response.error = win32Error(GetLastError());
        return response;
    }
    if (!WinHttpReceiveResponse(handle, nullptr)) {
        response.error = win32Error(GetLastError());
        return response;
    }

    DWORD status = 0, statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                             WINHTTP_NO_HEADER_INDEX)) {
        response.error = win32Error(GetLastError());
        return response;
    }
    response.status = static_cast<int>(status);

    std::vector<char> chunk(16 * 1024);
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(handle, chunk.data(), static_cast<DWORD>(chunk.size()), &read)) {
            response.error = win32Error(GetLastError());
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
