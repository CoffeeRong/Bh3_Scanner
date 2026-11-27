#include "integration_ports.hpp"
#include <type_traits>
static_assert(std::is_abstract_v<bh3_scanner::integration::LoginFlowPort>);
static_assert(std::is_default_constructible_v<bh3_scanner::integration::Result>);
int main() { return 0; }
