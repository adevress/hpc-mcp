#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <mhpc/error.hpp>
#include <mhpc/slurm_types.hpp>

namespace mhpc {

/// Pure parsers and argv builders for the Slurm CLI. They never touch the
/// network or the filesystem so they are fully unit-testable.

[[nodiscard]] std::vector<std::string> split_lines(std::string_view text);
[[nodiscard]] std::vector<std::string> split_fields(std::string_view line, char delimiter);
[[nodiscard]] std::string trim(std::string_view value);
[[nodiscard]] std::uint64_t parse_u64_or(std::string_view value, std::uint64_t fallback);
[[nodiscard]] std::vector<std::string> parse_csv(std::string_view value);
[[nodiscard]] std::vector<GpuSpec> parse_gres(std::string_view gres);

[[nodiscard]] Result<std::vector<PartitionInfo>> parse_sinfo_partitions(std::string_view text);
[[nodiscard]] Result<std::vector<NodeInfo>> parse_sinfo_nodes(std::string_view text);
[[nodiscard]] Result<NodeHardware> parse_scontrol_node(std::string_view text);
[[nodiscard]] Result<std::vector<JobInfo>> parse_squeue(std::string_view text);
[[nodiscard]] Result<JobInfo> parse_scontrol_job(std::string_view text);
[[nodiscard]] Result<JobInfo> parse_sacct(std::string_view text);
[[nodiscard]] Result<JobSubmitResult> parse_sbatch_output(std::string_view text);
[[nodiscard]] std::string parse_slurm_version(std::string_view text);

[[nodiscard]] std::vector<std::string> sinfo_partitions_argv();
[[nodiscard]] std::vector<std::string> sinfo_nodes_argv();
[[nodiscard]] std::vector<std::string> scontrol_node_argv(std::string_view node_name);
[[nodiscard]] std::vector<std::string> squeue_argv(bool all_users, std::string_view partition);
[[nodiscard]] std::vector<std::string> scontrol_job_argv(std::string_view job_id);
[[nodiscard]] std::vector<std::string> sacct_job_argv(std::string_view job_id);
[[nodiscard]] std::vector<std::string> sbatch_argv(const JobSubmitSpec& spec);
[[nodiscard]] std::vector<std::string> sinfo_version_argv();
[[nodiscard]] std::vector<std::string> scancel_argv(std::string_view job_id);
[[nodiscard]] std::vector<std::string> scontrol_hold_argv(std::string_view job_id);
[[nodiscard]] std::vector<std::string> scontrol_release_argv(std::string_view job_id);
[[nodiscard]] std::vector<std::string> scontrol_update_node_argv(std::string_view node_name, NodeAction action,
                                                                 std::string_view reason);

[[nodiscard]] Result<NodeAction> parse_node_action(std::string_view text);
[[nodiscard]] Status validate_job_id(std::string_view job_id);
[[nodiscard]] Status validate_identifier(std::string_view value, std::string_view field);
[[nodiscard]] Status validate_node_name(std::string_view value);
[[nodiscard]] Status validate_reason(std::string_view reason);
[[nodiscard]] Status validate_submit_spec(const JobSubmitSpec& spec);

} // namespace mhpc
