#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <mhpc/error.hpp>
#include <mhpc/json.hpp>

namespace mhpc {

/// Parsed /proc/meminfo (all values in KiB as reported by the kernel).
struct MemInfo {
  std::uint64_t total_kb = 0;
  std::uint64_t free_kb = 0;
  std::uint64_t available_kb = 0;
  std::uint64_t buffers_kb = 0;
  std::uint64_t cached_kb = 0;
  std::uint64_t swap_total_kb = 0;
  std::uint64_t swap_free_kb = 0;
};

/// Parsed /proc/loadavg.
struct LoadAverage {
  double one = 0.0;
  double five = 0.0;
  double fifteen = 0.0;
  std::uint64_t running = 0;
  std::uint64_t total = 0;
};

/// Parsed /proc/cpuinfo summary.
struct CpuSummary {
  std::string model;
  std::uint64_t cores = 0;
  std::uint64_t threads = 0;
};

/// Live resource view of the executor login node (the "CPU / RAM / arch" card).
struct HostInfo {
  std::string hostname;
  std::string username;
  std::string arch;
  std::string kernel;
  std::string os_name;
  std::string cpu_model;
  std::uint64_t cpu_cores = 0;
  std::uint64_t cpu_threads = 0;
  double load_1 = 0.0;
  double load_5 = 0.0;
  double load_15 = 0.0;
  std::uint64_t running_processes = 0;
  std::uint64_t total_processes = 0;
  std::uint64_t memory_total_mb = 0;
  std::uint64_t memory_free_mb = 0;
  std::uint64_t memory_available_mb = 0;
  std::uint64_t swap_total_mb = 0;
  std::uint64_t swap_free_mb = 0;
  std::uint64_t uptime_sec = 0;
};

[[nodiscard]] Result<MemInfo> parse_meminfo(std::string_view text);
[[nodiscard]] Result<LoadAverage> parse_loadavg(std::string_view text);
[[nodiscard]] Result<CpuSummary> parse_cpuinfo(std::string_view text);
[[nodiscard]] Result<std::uint64_t> parse_uptime(std::string_view text);
/// Reads a small text file (capped at 1 MiB) with POSIX I/O; never throws.
[[nodiscard]] Result<std::string> read_text_file(std::string_view path);

/// Collects the host view from /proc, uname and /etc/os-release. Missing files
/// only leave the matching fields at zero.
[[nodiscard]] HostInfo collect_host_info();

[[nodiscard]] Json host_info_to_json(const HostInfo& info);
[[nodiscard]] Result<HostInfo> host_info_from_json(const Json& value);

} // namespace mhpc
