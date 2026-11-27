#pragma once
#include <cstddef>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace scanner::secret {
inline void clear(std::string& value) {
    if (!value.empty()) SecureZeroMemory(value.data(), value.size());
    value.clear();
}

inline void clear(std::vector<unsigned char>& value) {
    if (!value.empty()) SecureZeroMemory(value.data(), value.size());
    value.clear();
}

// Owns a secret in a heap buffer that is wiped on destruction. Copying is
// disabled so credentials do not silently multiply across the address space.
class Buffer {
public:
    Buffer() = default;
    explicit Buffer(std::string value) : value_(std::move(value)) {}
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer(Buffer&& other) noexcept : value_(std::move(other.value_)) { other.value_.clear(); }
    Buffer& operator=(Buffer&& other) noexcept {
        if (this != &other) { clear(); value_ = std::move(other.value_); other.value_.clear(); }
        return *this;
    }
    ~Buffer() { clear(); }
    const std::string& str() const { return value_; }
    bool empty() const { return value_.empty(); }
    void clear() {
        if (!value_.empty()) SecureZeroMemory(value_.data(), value_.size());
        value_.clear();
    }

private:
    std::string value_;
};
} // namespace scanner::secret
