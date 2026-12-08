#include <mhpc/version.hpp>

#include <array>
#include <cstdint>
#include <string_view>

#include "mhpc/version_config.hpp"

namespace mhpc {

std::array<std::uint8_t, 3> version() noexcept {
  return {static_cast<std::uint8_t>(MHPC_VERSION_MAJOR), static_cast<std::uint8_t>(MHPC_VERSION_MINOR),
          static_cast<std::uint8_t>(MHPC_VERSION_PATCH)};
}

std::string_view version_string() noexcept { return MHPC_VERSION_STRING; }

} // namespace mhpc
