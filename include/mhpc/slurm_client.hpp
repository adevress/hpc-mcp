#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <dojio/dojio_memory.hpp>
#include <dojio/ring_engine.hpp>
#include <mhpc/error.hpp>
#include <mhpc/json.hpp>
#include <mhpc/slurm_types.hpp>
#include <mhpc/subprocess.hpp>

namespace mhpc {

/// Slurm CLI facade on the executor: builds injection-safe argv, runs the
/// commands through an ISubprocessRunner and returns the tool JSON contracts.
class SlurmClient {
public:
  using JsonCallback = std::function<void(dojio::RingEngine&, Result<Json>)>;
  using EnvCallback = std::function<void(dojio::RingEngine&, Result<SlurmEnvironment>)>;

  SlurmClient(dojio::RingEngine& ring, ISubprocessRunner& runner);

  /// Probes sinfo/bwrap availability (asynchronous).
  void detect(EnvCallback callback);

  /// Cluster summary (partitions + the caller's job counts).
  void overview(JsonCallback callback);
  void list_partitions(JsonCallback callback);
  void list_nodes(const Json& params, JsonCallback callback);
  void node_hardware(const Json& params, JsonCallback callback);
  void submit_job(const Json& params, JsonCallback callback);
  void list_jobs(const Json& params, JsonCallback callback);
  void get_job(const Json& params, JsonCallback callback);
  void cancel_job(const Json& params, JsonCallback callback);
  void hold_job(const Json& params, JsonCallback callback);
  void release_job(const Json& params, JsonCallback callback);
  void update_node(const Json& params, JsonCallback callback);
  /// Live resource view of the executor host.
  void host_info(JsonCallback callback);

  [[nodiscard]] const SlurmEnvironment& environment() const noexcept { return *environment_; }
  void set_environment(SlurmEnvironment environment) { *environment_ = std::move(environment); }

private:
  using RawCallback = std::function<void(dojio::RingEngine&, Result<SubprocessResult>)>;

  void run(std::vector<std::string> argv, std::string stdin_data, std::int32_t timeout_ms, RawCallback callback);

  dojio::RingEngine& ring_;
  ISubprocessRunner& runner_;
  dojio::SharedValue<SlurmEnvironment> environment_;
};

/// JSON builders shared with the executor RPC handlers.
[[nodiscard]] Json partitions_to_json(const std::vector<PartitionInfo>& partitions);
[[nodiscard]] Json nodes_to_json(const std::vector<NodeInfo>& nodes);
[[nodiscard]] Json node_hardware_to_json(const NodeHardware& hardware);
[[nodiscard]] Json jobs_to_json(const std::vector<JobInfo>& jobs);
[[nodiscard]] Json job_to_json(const JobInfo& job);
[[nodiscard]] Json submit_result_to_json(const JobSubmitResult& result, const JobSubmitSpec& spec);

/// JSON -> typed converters, the mirror of the `*_to_json` builders (used by the
/// WebGUI overview fragment).
[[nodiscard]] Result<std::vector<PartitionInfo>> partitions_from_json(const Json& value);
[[nodiscard]] Result<std::vector<NodeInfo>> nodes_from_json(const Json& value);
[[nodiscard]] Result<std::vector<JobInfo>> jobs_from_json(const Json& value);

} // namespace mhpc
