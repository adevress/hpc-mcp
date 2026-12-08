#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include <mhpc/error.hpp>

namespace mhpc {

/// Generates a fresh token as lowercase hex (`byte_count` random bytes).
[[nodiscard]] Result<std::string> generate_token(std::uint32_t byte_count = 32U);

/// Constant-time comparison of two token strings (length leaks by necessity).
[[nodiscard]] bool token_equals(std::string_view lhs, std::string_view rhs) noexcept;

/// Lowercase hex encoding of a byte buffer.
[[nodiscard]] std::string bytes_to_hex(std::span<const std::uint8_t> bytes);

} // namespace mhpc
