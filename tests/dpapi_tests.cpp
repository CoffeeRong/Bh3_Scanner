#include "dpapi.hpp"
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
using namespace scanner;
int main() {
    // This is a synthetic string, never a real account or token.
    const std::string sample = "synthetic-account-test-value";
    std::vector<unsigned char> original(sample.begin(), sample.end());
    auto encrypted = protectForCurrentUser(original);
    assert(encrypted && !encrypted.bytes.empty() && encrypted.bytes != original);
    auto decoded = unprotectForCurrentUser(encrypted.bytes);
    assert(decoded && decoded.bytes == original);
    auto modified = encrypted.bytes;
    modified.back() ^= 0x80;
    auto rejected = unprotectForCurrentUser(modified);
    assert(!rejected);
    auto empty = protectForCurrentUser({});
    assert(!empty && empty.error == ERROR_INVALID_PARAMETER);
    clearSensitive(decoded.bytes);
    clearSensitive(original);
    clearSensitive(encrypted.bytes);
    clearSensitive(modified);
    std::cout << "DPAPI tests passed (synthetic data only)\n";
}
