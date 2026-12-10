#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mhpc {

/// One Slurm partition / queue.
struct PartitionInfo {
  std::string name;
  std::string state;
  bool is_default = false;
  std::string time_limit;
  std::uint64_t nodes_total = 0;
  std::uint64_t nodes_allocated = 0;
  std::uint64_t nodes_idle = 0;
  std::uint64_t nodes_other = 0;
  std::uint64_t cpus_total = 0;
  std::uint64_t cpus_allocated = 0;
  std::uint64_t cpus_idle = 0;
  std::uint64_t cpus_other = 0;
  std::string max_mem_per_node;
  std::string gres;
};

/// One compute node as reported by sinfo.
struct NodeInfo {
  std::string name;
  std::string partition;
  std::string state;
  std::uint64_t cpus_total = 0;
  std::uint64_t cpus_allocated = 0;
  std::uint64_t cpus_idle = 0;
  std::uint64_t cpus_other = 0;
  std::uint64_t memory_mb = 0;
  std::uint64_t alloc_mem_mb = 0;
  std::uint64_t free_mem_mb = 0;
  std::string gres;
  std::string gres_used;
  std::string features;
};

struct GpuSpec {
  std::string type;
  std::uint64_t count = 0;
};

/// Detailed hardware view of one node (scontrol show node).
struct NodeHardware {
  std::string node_name;
  std::string arch;
  std::string os;
  std::string state;
  std::uint64_t sockets = 0;
  std::uint64_t cores_per_socket = 0;
  std::uint64_t threads_per_core = 0;
  std::uint64_t cpus_total = 0;
  std::uint64_t cpus_alloc = 0;
  std::uint64_t memory_mb = 0;
  std::uint64_t alloc_mem_mb = 0;
  std::uint64_t free_mem_mb = 0;
  std::vector<GpuSpec> gpus;
  std::vector<std::string> nics;
  std::vector<std::string> features;
  std::vector<std::string> partitions;
  std::string gres;
  std::string cfg_tres;
  std::string alloc_tres;
};

/// One Slurm job (active or historical).
struct JobInfo {
  std::string job_id;
  std::string name;
  std::string partition;
  std::string state;
  std::string user;
  std::string account;
  std::string qos;
  std::string reason;
  std::string work_dir;
  std::string stdout_path;
  std::string stderr_path;
  std::uint64_t nodes = 0;
  std::uint64_t ntasks = 0;
  std::uint64_t cpus = 0;
  std::string time_used;
  std::string time_limit;
  std::string submit_time;
  std::string start_time;
  std::string end_time;
  std::string exit_code;
  std::string source; // "scontrol" or "sacct"
};

/// Node control actions exposed by `slurm_update_node`.
enum class NodeAction : std::uint8_t {
  Drain = 0,
  Resume = 1,
};

/// Bit positions for the submission flags.
struct JobSubmitFlag {
  static constexpr std::uint64_t k_exclusive = 0;
  static constexpr std::uint64_t k_sandbox_wrap = 1;
  static constexpr std::uint64_t k_count = 2;
};

/// The subset of sbatch the MCP surface exposes.
struct JobSubmitSpec {
  std::string script;
  std::string name;
  std::string partition;
  std::string qos;
  std::string account;
  std::string mem;
  std::string gres;
  std::string time_limit;
  std::string working_dir;
  std::string output_path;
  std::string error_path;
  std::optional<std::int64_t> ntasks;
  std::optional<std::int64_t> nodes;
  std::optional<std::int64_t> cpus_per_task;
  std::bitset<JobSubmitFlag::k_count> flags{};

  [[nodiscard]] bool flag(std::uint64_t index) const noexcept { return flags.test(static_cast<std::size_t>(index)); }
  void set_flag(std::uint64_t index, bool value) noexcept { flags.set(static_cast<std::size_t>(index), value); }
};

/// Result of an sbatch submission.
struct JobSubmitResult {
  std::string job_id;
  std::string cluster;
};

/// Detected Slurm / sandbox tooling on the executor host.
struct SlurmEnvironment {
  bool slurm_available = false;
  std::string slurm_version;
  bool bwrap_available = false;
  std::string bwrap_version;
};

/// One MCP/AI job log stream descriptor.
enum class LogStream : std::uint8_t {
  Stdout = 0,
  Stderr = 1,
};

} // namespace mhpc
