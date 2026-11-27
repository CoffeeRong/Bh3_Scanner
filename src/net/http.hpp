#pragma once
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
class WinHttpTransport final : public Transport {
public:
    WinHttpTransport();
    ~WinHttpTransport() override;
    WinHttpTransport(const WinHttpTransport&) = delete;
    WinHttpTransport& operator=(const WinHttpTransport&) = delete;

    Response send(const Request& request) override;

private:
    void* session_ = nullptr;
};
} // namespace scanner::net
