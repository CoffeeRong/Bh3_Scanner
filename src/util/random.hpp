#pragma once
#include <string>

namespace scanner::random {
// Cryptographically random RFC 4122 version 4 UUID, lowercase, 36 characters.
std::string uuidV4();
} // namespace scanner::random
