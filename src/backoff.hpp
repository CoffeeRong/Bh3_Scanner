#pragma once
#include <array>
#include <chrono>
#include <cstddef>
namespace scanner {
class Backoff {
public:
    std::chrono::milliseconds next() {
        constexpr std::array<int, 5> steps{100, 250, 500, 1000, 2000};
        const auto delay = steps[index_];
        if (index_ + 1 < steps.size()) ++index_;
        return std::chrono::milliseconds(delay);
    }
    void reset() { index_ = 0; }
private:
    std::size_t index_ = 0;
};
}
