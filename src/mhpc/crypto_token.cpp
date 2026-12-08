#include <mhpc/crypto_token.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <sodium.h>

namespace mhpc {

std::string bytes_to_hex(std::span<const std::uint8_t> bytes) {
  static constexpr std::string_view k_hex = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2U);
  for (const std::uint8_t byte : bytes) {
    out.push_back(k_hex[static_cast<std::size_t>(byte >> 4U)]);
    out.push_back(k_hex[static_cast<std::size_t>(byte & 0x0FU)]);
  }
  return out;
}

Result<std::string> generate_token(std::uint32_t byte_count) {
  if (byte_count == 0U) {
    return make_error(ErrorOpcode::InvalidArgument, "token byte count must be positive");
  }
  if (sodium_init() < 0) {
    return make_error(ErrorOpcode::InternalError, "libsodium initialization failed");
  }
  std::vector<std::uint8_t> buffer(static_cast<std::size_t>(byte_count));
  randombytes_buf(buffer.data(), buffer.size());
  return bytes_to_hex(buffer);
}

bool token_equals(std::string_view lhs, std::string_view rhs) noexcept {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  if (lhs.empty()) {
    return false;
  }
  return sodium_memcmp(lhs.data(), rhs.data(), lhs.size()) == 0;
}

} // namespace mhpc
