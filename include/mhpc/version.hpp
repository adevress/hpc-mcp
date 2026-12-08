#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace mhpc {

/// Returns the (major, minor, patch) build version, generated from mhpc.pc.in.
[[nodiscard]] std::array<std::uint8_t, 3> version() noexcept;

/// Returns the build version as "major.minor.patch".
[[nodiscard]] std::string_view version_string() noexcept;

} // namespace mhpc
