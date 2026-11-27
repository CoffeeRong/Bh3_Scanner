// Account vault tests: DPAPI round-trip on synthetic data only.
//
// Scratch space comes from test_support::makeScratchDir(), which reports exactly
// why it could not create a directory instead of aborting inside an assert().
#include "account_vault.hpp"
#include "test_temp.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace {

#define CHECK(x)                                                                          \
    do {                                                                                  \
        if (!(x)) {                                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);              \
            std::fflush(stderr);                                                          \
            return 1;                                                                     \
        }                                                                                 \
    } while (0)

int run() {
    using namespace scanner;

    std::filesystem::path dir;
    try {
        dir = test_support::makeScratchDir(L"vault");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }

    const auto path = dir / L"accounts.dat";
    const std::string synthetic = "synthetic-test-account-not-a-real-token";
    std::vector<unsigned char> input(synthetic.begin(), synthetic.end());
    CHECK(saveEncrypted(path, input));

    auto output = loadEncrypted(path);
    CHECK(static_cast<bool>(output));
    CHECK(output.bytes == input);
    clearSensitive(output.bytes);

    const std::string second = "second-synthetic-value";
    std::vector<unsigned char> input2(second.begin(), second.end());
    CHECK(saveEncrypted(path, input2));

    auto replaced = loadEncrypted(path);
    CHECK(static_cast<bool>(replaced));
    CHECK(replaced.bytes == input2);
    clearSensitive(replaced.bytes);

    clearSensitive(input);
    clearSensitive(input2);

    std::error_code ec;
    std::filesystem::remove(path, ec);
    CHECK(!ec);
    CHECK(!loadEncrypted(path));

    test_support::removeScratchDir(dir);
    std::puts("Vault tests passed (synthetic data only)");
    return 0;
}

} // namespace

int main() {
    try {
        return run();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL (exception): %s\n", error.what());
        return 1;
    }
}
