#pragma once
#include <chrono>
#include <cstdint>
namespace scanner {
// Monotonic time measures elapsed age; -1 means there is no successful decode.
class DecodeAge {
public:
    using Clock = std::chrono::steady_clock;
    void mark(Clock::time_point now) { last_ = now; known_ = true; }
    void clear() { known_ = false; }
    std::int64_t ageMs(Clock::time_point now) const {
        if (!known_) return -1;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_).count();
        return elapsed < 0 ? 0 : static_cast<std::int64_t>(elapsed);
    }
private:
    Clock::time_point last_{};
    bool known_ = false;
};
}
