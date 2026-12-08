#pragma once

#include <cstdint>
#include <string>

namespace mhpc {

struct ExecutorRunOptions {
  std::string server_addr;
  std::string name;
  std::string workdir;
  std::string bwrap_path = "bwrap";
  bool strict_sandbox = false;
  std::string derp_map_url;
  bool verbose = false;
};

/// Runs `mhpc executor` until the process is stopped. Returns a process exit code.
int run_executor(const ExecutorRunOptions& options);

} // namespace mhpc
