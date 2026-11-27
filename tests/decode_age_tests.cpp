#include "decode_age.hpp"
#include <cassert>
#include <chrono>
int main() {
    using namespace std::chrono_literals;
    scanner::DecodeAge age;
    auto t = scanner::DecodeAge::Clock::time_point{};
    assert(age.ageMs(t) == -1);
    age.mark(t);
    assert(age.ageMs(t + 1250ms) == 1250);
    assert(age.ageMs(t - 1ms) == 0);
    age.mark(t + 2s);
    assert(age.ageMs(t + 2500ms) == 500);
    age.clear();
    assert(age.ageMs(t + 3s) == -1);
}
