#pragma once

#include <cstdint>
#include <string>

namespace mhpc {

struct ServerRunOptions {
  std::uint32_t bind_address = 0x7F000001U; // 127.0.0.1
  std::uint16_t port = 8080;
  std::int64_t region_id = -1;
  std::string derp_map_url;
  bool no_tunnel = false;
  bool print_mcp_token = false;
  bool verbose = false;
};

/// Runs `mhpc serve` until the process is stopped. Returns a process exit code.
int run_server(const ServerRunOptions& options);

} // namespace mhpc
