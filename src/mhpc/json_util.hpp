#pragma once

// Internal helpers around mhpc::Json. The public value type lives in
// <mhpc/json.hpp>; this header adds the small formatting helpers shared by the
// RPC and MCP codecs.

#include <cstdint>
#include <string>

#include <fmt/format.h>
#include <mhpc/json.hpp>

namespace mhpc::detail {

/// Renders a double in a JSON-compatible representation.
[[nodiscard]] inline std::string json_number(double value) {
  return fmt::format("{}", value);
}

} // namespace mhpc::detail
