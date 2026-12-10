#include <mhpc/slurm_client.hpp>

#include <chrono>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mhpc/host_info.hpp>
#include <mhpc/slurm_parser.hpp>

namespace mhpc {

namespace {

[[nodiscard]] std::optional<std::string> param_string(const Json& params, std::string_view key) {
  const std::optional<std::string_view> value = params.string_at(key);
  if (!value.has_value() || value->empty()) {
    return std::nullopt;
  }
  return std::string{*value};
}

[[nodiscard]] bool param_bool(const Json& params, std::string_view key, bool fallback) {
  const std::optional<bool> value = params.bool_at(key);
  return value.value_or(fallback);
}

[[nodiscard]] std::optional<std::int64_t> param_int(const Json& params, std::string_view key) {
  return params.int_at(key);
}

/// Turns a non-zero subprocess exit into a SlurmCommandFailed error.
[[nodiscard]] Result<SubprocessResult> require_success(Result<SubprocessResult> result, std::string_view context) {
  if (!result) {
    return result.error();
  }
  if (result->exit_code != 0) {
    std::string message{"slurm command failed ("};
    message += context;
    message += "): ";
    message += result->stderr_text.empty() ? result->stdout_text : result->stderr_text;
    return make_error(ErrorOpcode::SlurmCommandFailed, std::move(message));
  }
  return result;
}

} // namespace

Json partitions_to_json(const std::vector<PartitionInfo>& partitions) {
  Json list = Json::array();
  for (const PartitionInfo& partition : partitions) {
    Json entry = Json::object();
    entry.set("name", Json::string(partition.name));
    entry.set("state", Json::string(partition.state));
    entry.set("is_default", Json::boolean(partition.is_default));
    entry.set("time_limit", Json::string(partition.time_limit));
    entry.set("nodes_total", Json::integer(static_cast<std::int64_t>(partition.nodes_total)));
    entry.set("nodes_allocated", Json::integer(static_cast<std::int64_t>(partition.nodes_allocated)));
    entry.set("nodes_idle", Json::integer(static_cast<std::int64_t>(partition.nodes_idle)));
    entry.set("nodes_other", Json::integer(static_cast<std::int64_t>(partition.nodes_other)));
    entry.set("cpus_total", Json::integer(static_cast<std::int64_t>(partition.cpus_total)));
    entry.set("cpus_allocated", Json::integer(static_cast<std::int64_t>(partition.cpus_allocated)));
    entry.set("cpus_idle", Json::integer(static_cast<std::int64_t>(partition.cpus_idle)));
    entry.set("max_mem_per_node", Json::string(partition.max_mem_per_node));
    entry.set("gres", Json::string(partition.gres));
    list.push_back(std::move(entry));
  }
  Json out = Json::object();
  out.set("partitions", std::move(list));
  return out;
}

Json nodes_to_json(const std::vector<NodeInfo>& nodes) {
  Json list = Json::array();
  for (const NodeInfo& node : nodes) {
    Json entry = Json::object();
    entry.set("name", Json::string(node.name));
    entry.set("partition", Json::string(node.partition));
    entry.set("state", Json::string(node.state));
    entry.set("cpus_total", Json::integer(static_cast<std::int64_t>(node.cpus_total)));
    entry.set("cpus_allocated", Json::integer(static_cast<std::int64_t>(node.cpus_allocated)));
    entry.set("cpus_idle", Json::integer(static_cast<std::int64_t>(node.cpus_idle)));
    entry.set("memory_mb", Json::integer(static_cast<std::int64_t>(node.memory_mb)));
    entry.set("alloc_mem_mb", Json::integer(static_cast<std::int64_t>(node.alloc_mem_mb)));
    entry.set("gres", Json::string(node.gres));
    entry.set("gres_used", Json::string(node.gres_used));
    entry.set("features", Json::string(node.features));
    list.push_back(std::move(entry));
  }
  Json out = Json::object();
  out.set("nodes", std::move(list));
  return out;
}

Json node_hardware_to_json(const NodeHardware& hardware) {
  Json out = Json::object();
  out.set("node_name", Json::string(hardware.node_name));
  out.set("arch", Json::string(hardware.arch));
  out.set("os", Json::string(hardware.os));
  out.set("state", Json::string(hardware.state));
  out.set("sockets", Json::integer(static_cast<std::int64_t>(hardware.sockets)));
  out.set("cores_per_socket", Json::integer(static_cast<std::int64_t>(hardware.cores_per_socket)));
  out.set("threads_per_core", Json::integer(static_cast<std::int64_t>(hardware.threads_per_core)));
  out.set("cpus_total", Json::integer(static_cast<std::int64_t>(hardware.cpus_total)));
  out.set("cpus_alloc", Json::integer(static_cast<std::int64_t>(hardware.cpus_alloc)));
  out.set("memory_mb", Json::integer(static_cast<std::int64_t>(hardware.memory_mb)));
  out.set("free_mem_mb", Json::integer(static_cast<std::int64_t>(hardware.free_mem_mb)));
  out.set("gres", Json::string(hardware.gres));
  out.set("cfg_tres", Json::string(hardware.cfg_tres));
  out.set("alloc_tres", Json::string(hardware.alloc_tres));
  Json gpus = Json::array();
  for (const GpuSpec& gpu : hardware.gpus) {
    Json entry = Json::object();
    entry.set("type", Json::string(gpu.type));
    entry.set("count", Json::integer(static_cast<std::int64_t>(gpu.count)));
    gpus.push_back(std::move(entry));
  }
  out.set("gpus", std::move(gpus));
  Json nics = Json::array();
  for (const std::string& nic : hardware.nics) {
    nics.push_back(Json::string(nic));
  }
  out.set("nics", std::move(nics));
  Json features = Json::array();
  for (const std::string& feature : hardware.features) {
    features.push_back(Json::string(feature));
  }
  out.set("features", std::move(features));
  Json partitions = Json::array();
  for (const std::string& partition : hardware.partitions) {
    partitions.push_back(Json::string(partition));
  }
  out.set("partitions", std::move(partitions));
  return out;
}

Json job_to_json(const JobInfo& job) {
  Json out = Json::object();
  out.set("job_id", Json::string(job.job_id));
  out.set("name", Json::string(job.name));
  out.set("partition", Json::string(job.partition));
  out.set("state", Json::string(job.state));
  out.set("user", Json::string(job.user));
  out.set("account", Json::string(job.account));
  out.set("qos", Json::string(job.qos));
  out.set("reason", Json::string(job.reason));
  out.set("work_dir", Json::string(job.work_dir));
  out.set("stdout_path", Json::string(job.stdout_path));
  out.set("stderr_path", Json::string(job.stderr_path));
  out.set("nodes", Json::integer(static_cast<std::int64_t>(job.nodes)));
  out.set("ntasks", Json::integer(static_cast<std::int64_t>(job.ntasks)));
  out.set("cpus", Json::integer(static_cast<std::int64_t>(job.cpus)));
  out.set("time_used", Json::string(job.time_used));
  out.set("time_limit", Json::string(job.time_limit));
  out.set("submit_time", Json::string(job.submit_time));
  out.set("start_time", Json::string(job.start_time));
  out.set("end_time", Json::string(job.end_time));
  out.set("exit_code", Json::string(job.exit_code));
  out.set("source", Json::string(job.source));
  return out;
}

Json jobs_to_json(const std::vector<JobInfo>& jobs) {
  Json list = Json::array();
  for (const JobInfo& job : jobs) {
    list.push_back(job_to_json(job));
  }
  Json out = Json::object();
  out.set("jobs", std::move(list));
  return out;
}

Json submit_result_to_json(const JobSubmitResult& result, const JobSubmitSpec& spec) {
  Json out = Json::object();
  out.set("job_id", Json::string(result.job_id));
  out.set("cluster", Json::string(result.cluster));
  out.set("working_dir", Json::string(spec.working_dir));
  out.set("output_path", Json::string(spec.output_path));
  out.set("error_path", Json::string(spec.error_path));
  out.set("sandbox_wrapped", Json::boolean(spec.flag(JobSubmitFlag::k_sandbox_wrap)));
  return out;
}

namespace {

/// Returns an object field, or an empty array when it is missing.
[[nodiscard]] Json json_field_or_empty(const Json& value, std::string_view key) {
  const Json* found = value.find(key);
  if (found == nullptr) {
    return Json::array();
  }
  return *found;
}

[[nodiscard]] std::string json_string(const Json& value, std::string_view key) {
  return std::string{value.string_at(key).value_or("")};
}

[[nodiscard]] std::uint64_t json_uint(const Json& value, std::string_view key) {
  const std::optional<std::int64_t> found = value.int_at(key);
  if (!found.has_value() || *found < 0) {
    return 0U;
  }
  return static_cast<std::uint64_t>(*found);
}

} // namespace

Result<std::vector<PartitionInfo>> partitions_from_json(const Json& value) {
  const Json* list = value.find("partitions");
  if (list == nullptr || !list->is_array()) {
    return make_error(ErrorOpcode::ProtocolError, "missing partitions array");
  }
  std::vector<PartitionInfo> partitions;
  partitions.reserve(list->array_items().size());
  for (const Json& entry : list->array_items()) {
    PartitionInfo partition{};
    partition.name = json_string(entry, "name");
    partition.state = json_string(entry, "state");
    partition.is_default = entry.bool_at("is_default").value_or(false);
    partition.time_limit = json_string(entry, "time_limit");
    partition.nodes_total = json_uint(entry, "nodes_total");
    partition.nodes_allocated = json_uint(entry, "nodes_allocated");
    partition.nodes_idle = json_uint(entry, "nodes_idle");
    partition.nodes_other = json_uint(entry, "nodes_other");
    partition.cpus_total = json_uint(entry, "cpus_total");
    partition.cpus_allocated = json_uint(entry, "cpus_allocated");
    partition.cpus_idle = json_uint(entry, "cpus_idle");
    partition.max_mem_per_node = json_string(entry, "max_mem_per_node");
    partition.gres = json_string(entry, "gres");
    partitions.push_back(std::move(partition));
  }
  return partitions;
}

Result<std::vector<NodeInfo>> nodes_from_json(const Json& value) {
  const Json* list = value.find("nodes");
  if (list == nullptr || !list->is_array()) {
    return make_error(ErrorOpcode::ProtocolError, "missing nodes array");
  }
  std::vector<NodeInfo> nodes;
  nodes.reserve(list->array_items().size());
  for (const Json& entry : list->array_items()) {
    NodeInfo node{};
    node.name = json_string(entry, "name");
    node.partition = json_string(entry, "partition");
    node.state = json_string(entry, "state");
    node.cpus_total = json_uint(entry, "cpus_total");
    node.cpus_allocated = json_uint(entry, "cpus_allocated");
    node.cpus_idle = json_uint(entry, "cpus_idle");
    node.memory_mb = json_uint(entry, "memory_mb");
    node.alloc_mem_mb = json_uint(entry, "alloc_mem_mb");
    node.gres = json_string(entry, "gres");
    node.gres_used = json_string(entry, "gres_used");
    node.features = json_string(entry, "features");
    nodes.push_back(std::move(node));
  }
  return nodes;
}

Result<std::vector<JobInfo>> jobs_from_json(const Json& value) {
  const Json* list = value.find("jobs");
  if (list == nullptr || !list->is_array()) {
    return make_error(ErrorOpcode::ProtocolError, "missing jobs array");
  }
  std::vector<JobInfo> jobs;
  jobs.reserve(list->array_items().size());
  for (const Json& entry : list->array_items()) {
    JobInfo job{};
    job.job_id = json_string(entry, "job_id");
    job.name = json_string(entry, "name");
    job.partition = json_string(entry, "partition");
    job.state = json_string(entry, "state");
    job.user = json_string(entry, "user");
    job.account = json_string(entry, "account");
    job.qos = json_string(entry, "qos");
    job.reason = json_string(entry, "reason");
    job.work_dir = json_string(entry, "work_dir");
    job.stdout_path = json_string(entry, "stdout_path");
    job.stderr_path = json_string(entry, "stderr_path");
    job.nodes = json_uint(entry, "nodes");
    job.ntasks = json_uint(entry, "ntasks");
    job.cpus = json_uint(entry, "cpus");
    job.time_used = json_string(entry, "time_used");
    job.time_limit = json_string(entry, "time_limit");
    job.submit_time = json_string(entry, "submit_time");
    job.start_time = json_string(entry, "start_time");
    job.end_time = json_string(entry, "end_time");
    job.exit_code = json_string(entry, "exit_code");
    job.source = json_string(entry, "source");
    jobs.push_back(std::move(job));
  }
  return jobs;
}

SlurmClient::SlurmClient(dojio::RingEngine& ring, ISubprocessRunner& runner)
    : ring_(ring), runner_(runner),
      environment_(dojio::SharedValue<SlurmEnvironment>::make(std::pmr::get_default_resource())) {}

void SlurmClient::run(std::vector<std::string> argv, std::string stdin_data, std::int32_t timeout_ms,
                      RawCallback callback) {
  SubprocessRequest request{};
  request.argv = std::move(argv);
  request.stdin_data = std::move(stdin_data);
  request.timeout = std::chrono::milliseconds(timeout_ms);
  runner_.run(ring_, std::move(request),
              [callback = std::move(callback)](dojio::RingEngine& ring, Result<SubprocessResult> result) {
                callback(ring, std::move(result));
              });
}

void SlurmClient::detect(EnvCallback callback) {
  auto environment = environment_;
  auto* runner = &runner_;
  run(sinfo_version_argv(), {}, 5000,
      [environment, runner, callback = std::move(callback)](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        if (result && result->exit_code == 0) {
          environment->slurm_available = true;
          environment->slurm_version = parse_slurm_version(result->stdout_text);
        } else {
          environment->slurm_available = false;
        }
        SubprocessRequest probe{};
        probe.argv = {"bwrap", "--version"};
        probe.timeout = std::chrono::milliseconds(5000);
        runner->run(ring, std::move(probe),
                    [environment, callback = std::move(callback)](dojio::RingEngine& probe_ring,
                                                                  Result<SubprocessResult> probe_result) {
                      if (probe_result && probe_result->exit_code == 0) {
                        environment->bwrap_available = true;
                        environment->bwrap_version = trim(probe_result->stdout_text);
                      } else {
                        environment->bwrap_available = false;
                      }
                      callback(probe_ring, *environment);
                    });
      });
}

void SlurmClient::list_partitions(JsonCallback callback) {
  run(sinfo_partitions_argv(), {}, 15000,
      [callback = std::move(callback)](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "sinfo");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Result<std::vector<PartitionInfo>> partitions = parse_sinfo_partitions(checked->stdout_text);
        if (!partitions) {
          callback(ring, partitions.error());
          return;
        }
        callback(ring, partitions_to_json(*partitions));
      });
}

void SlurmClient::list_nodes(const Json& params, JsonCallback callback) {
  const std::optional<std::string> partition = param_string(params, "partition");
  const std::optional<std::string> state = param_string(params, "state");
  if (partition.has_value()) {
    Status valid = validate_identifier(*partition, "partition");
    if (!valid) {
      callback(ring_, valid.error());
      return;
    }
  }
  run(sinfo_nodes_argv(), {}, 15000,
      [callback = std::move(callback), partition, state](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "sinfo -N");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Result<std::vector<NodeInfo>> nodes = parse_sinfo_nodes(checked->stdout_text);
        if (!nodes) {
          callback(ring, nodes.error());
          return;
        }
        std::vector<NodeInfo> filtered;
        for (NodeInfo& node : *nodes) {
          if (partition.has_value() && node.partition != *partition) {
            continue;
          }
          if (state.has_value() && node.state.find(*state) == std::string::npos) {
            continue;
          }
          filtered.push_back(std::move(node));
        }
        callback(ring, nodes_to_json(filtered));
      });
}

void SlurmClient::node_hardware(const Json& params, JsonCallback callback) {
  const std::optional<std::string> node_name = param_string(params, "node_name");
  if (!node_name.has_value()) {
    callback(ring_, make_error(ErrorOpcode::InvalidArgument, "node_name is required"));
    return;
  }
  Status valid = validate_node_name(*node_name);
  if (!valid) {
    callback(ring_, valid.error());
    return;
  }
  run(scontrol_node_argv(*node_name), {}, 15000,
      [callback = std::move(callback)](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "scontrol show node");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Result<NodeHardware> hardware = parse_scontrol_node(checked->stdout_text);
        if (!hardware) {
          callback(ring, hardware.error());
          return;
        }
        callback(ring, node_hardware_to_json(*hardware));
      });
}

void SlurmClient::submit_job(const Json& params, JsonCallback callback) {
  JobSubmitSpec spec{};
  spec.script = param_string(params, "script").value_or("");
  spec.name = param_string(params, "name").value_or("");
  spec.partition = param_string(params, "partition").value_or("");
  spec.qos = param_string(params, "qos").value_or("");
  spec.account = param_string(params, "account").value_or("");
  spec.mem = param_string(params, "mem").value_or("");
  spec.gres = param_string(params, "gres").value_or("");
  spec.time_limit = param_string(params, "time_limit").value_or("");
  spec.working_dir = param_string(params, "working_dir").value_or("");
  spec.output_path = param_string(params, "output_path").value_or("");
  spec.error_path = param_string(params, "error_path").value_or("");
  spec.ntasks = param_int(params, "ntasks");
  spec.nodes = param_int(params, "nodes");
  spec.cpus_per_task = param_int(params, "cpus_per_task");
  spec.set_flag(JobSubmitFlag::k_exclusive, param_bool(params, "exclusive", false));
  spec.set_flag(JobSubmitFlag::k_sandbox_wrap, param_bool(params, "sandbox_wrap", false));

  Status valid = validate_submit_spec(spec);
  if (!valid) {
    callback(ring_, valid.error());
    return;
  }
  run(sbatch_argv(spec), spec.script, 30000,
      [callback = std::move(callback), spec](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "sbatch");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Result<JobSubmitResult> submit = parse_sbatch_output(checked->stdout_text);
        if (!submit) {
          callback(ring, submit.error());
          return;
        }
        callback(ring, submit_result_to_json(*submit, spec));
      });
}

void SlurmClient::list_jobs(const Json& params, JsonCallback callback) {
  const bool all_users = param_bool(params, "all_users", false);
  const std::optional<std::string> partition = param_string(params, "partition");
  if (partition.has_value()) {
    Status valid = validate_identifier(*partition, "partition");
    if (!valid) {
      callback(ring_, valid.error());
      return;
    }
  }
  run(squeue_argv(all_users, partition.value_or("")), {}, 15000,
      [callback = std::move(callback)](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "squeue");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Result<std::vector<JobInfo>> jobs = parse_squeue(checked->stdout_text);
        if (!jobs) {
          callback(ring, jobs.error());
          return;
        }
        callback(ring, jobs_to_json(*jobs));
      });
}

void SlurmClient::get_job(const Json& params, JsonCallback callback) {
  const std::optional<std::string> job_id = param_string(params, "job_id");
  if (!job_id.has_value()) {
    callback(ring_, make_error(ErrorOpcode::InvalidArgument, "job_id is required"));
    return;
  }
  Status valid = validate_job_id(*job_id);
  if (!valid) {
    callback(ring_, valid.error());
    return;
  }
  auto* runner = &runner_;
  auto* engine = &ring_;
  run(scontrol_job_argv(*job_id), {}, 15000,
      [callback = std::move(callback), job_id, runner, engine](dojio::RingEngine& ring,
                                                               Result<SubprocessResult> result) {
        if (result && result->exit_code == 0) {
          Result<JobInfo> job = parse_scontrol_job(result->stdout_text);
          if (job) {
            callback(ring, job_to_json(*job));
            return;
          }
        }
        // Fall back to sacct for finished jobs.
        SubprocessRequest fallback{};
        fallback.argv = sacct_job_argv(*job_id);
        fallback.timeout = std::chrono::milliseconds(15000);
        runner->run(*engine, std::move(fallback),
                    [callback = std::move(callback)](dojio::RingEngine& acc_ring, Result<SubprocessResult> acc_result) {
                      Result<SubprocessResult> checked = require_success(std::move(acc_result), "sacct");
                      if (!checked) {
                        callback(acc_ring, checked.error());
                        return;
                      }
                      Result<JobInfo> job = parse_sacct(checked->stdout_text);
                      if (!job) {
                        callback(acc_ring, job.error());
                        return;
                      }
                      callback(acc_ring, job_to_json(*job));
                    });
      });
}

void SlurmClient::overview(JsonCallback callback) {
  struct OverviewState {
    Json payload = Json::object();
    std::int32_t pending = 3;
    bool finished = false;
    JsonCallback callback;
  };
  auto state = dojio::SharedValue<OverviewState>::make(std::pmr::get_default_resource());
  state->callback = std::move(callback);

  list_partitions([state](dojio::RingEngine& ring, Result<Json> result) {
    if (state->finished) {
      return;
    }
    if (!result) {
      state->finished = true;
      state->callback(ring, result.error());
      return;
    }
    state->payload.set("partitions", json_field_or_empty(*result, "partitions"));
    state->pending -= 1;
    if (state->pending == 0) {
      state->finished = true;
      state->callback(ring, state->payload);
    }
  });
  list_nodes(Json::object(), [state](dojio::RingEngine& ring, Result<Json> result) {
    if (state->finished) {
      return;
    }
    if (!result) {
      state->finished = true;
      state->callback(ring, result.error());
      return;
    }
    state->payload.set("nodes", json_field_or_empty(*result, "nodes"));
    state->pending -= 1;
    if (state->pending == 0) {
      state->finished = true;
      state->callback(ring, state->payload);
    }
  });
  list_jobs(Json::object(), [state](dojio::RingEngine& ring, Result<Json> result) {
    if (state->finished) {
      return;
    }
    if (!result) {
      state->finished = true;
      state->callback(ring, result.error());
      return;
    }
    state->payload.set("jobs", json_field_or_empty(*result, "jobs"));
    state->pending -= 1;
    if (state->pending == 0) {
      state->finished = true;
      state->callback(ring, state->payload);
    }
  });
}

void SlurmClient::host_info(JsonCallback callback) { callback(ring_, host_info_to_json(collect_host_info())); }

void SlurmClient::cancel_job(const Json& params, JsonCallback callback) {
  const std::optional<std::string> job_id = param_string(params, "job_id");
  if (!job_id.has_value()) {
    callback(ring_, make_error(ErrorOpcode::InvalidArgument, "job_id is required"));
    return;
  }
  Status valid = validate_job_id(*job_id);
  if (!valid) {
    callback(ring_, valid.error());
    return;
  }
  run(scancel_argv(*job_id), {}, 15000,
      [callback = std::move(callback), job_id = *job_id](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "scancel");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Json out = Json::object();
        out.set("job_id", Json::string(job_id));
        out.set("action", Json::string("cancel"));
        out.set("result", Json::string(trim(checked->stdout_text)));
        callback(ring, std::move(out));
      });
}

void SlurmClient::hold_job(const Json& params, JsonCallback callback) {
  const std::optional<std::string> job_id = param_string(params, "job_id");
  if (!job_id.has_value()) {
    callback(ring_, make_error(ErrorOpcode::InvalidArgument, "job_id is required"));
    return;
  }
  Status valid = validate_job_id(*job_id);
  if (!valid) {
    callback(ring_, valid.error());
    return;
  }
  run(scontrol_hold_argv(*job_id), {}, 15000,
      [callback = std::move(callback), job_id = *job_id](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "scontrol hold");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Json out = Json::object();
        out.set("job_id", Json::string(job_id));
        out.set("action", Json::string("hold"));
        out.set("result", Json::string(trim(checked->stdout_text)));
        callback(ring, std::move(out));
      });
}

void SlurmClient::release_job(const Json& params, JsonCallback callback) {
  const std::optional<std::string> job_id = param_string(params, "job_id");
  if (!job_id.has_value()) {
    callback(ring_, make_error(ErrorOpcode::InvalidArgument, "job_id is required"));
    return;
  }
  Status valid = validate_job_id(*job_id);
  if (!valid) {
    callback(ring_, valid.error());
    return;
  }
  run(scontrol_release_argv(*job_id), {}, 15000,
      [callback = std::move(callback), job_id = *job_id](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "scontrol release");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Json out = Json::object();
        out.set("job_id", Json::string(job_id));
        out.set("action", Json::string("release"));
        out.set("result", Json::string(trim(checked->stdout_text)));
        callback(ring, std::move(out));
      });
}

void SlurmClient::update_node(const Json& params, JsonCallback callback) {
  const std::optional<std::string> node_name = param_string(params, "node_name");
  const std::optional<std::string> action_text = param_string(params, "action");
  const std::string reason = param_string(params, "reason").value_or("");
  if (!node_name.has_value() || !action_text.has_value()) {
    callback(ring_, make_error(ErrorOpcode::InvalidArgument, "node_name and action are required"));
    return;
  }
  Status valid = validate_node_name(*node_name);
  if (!valid) {
    callback(ring_, valid.error());
    return;
  }
  valid = validate_reason(reason);
  if (!valid) {
    callback(ring_, valid.error());
    return;
  }
  Result<NodeAction> action = parse_node_action(*action_text);
  if (!action) {
    callback(ring_, action.error());
    return;
  }
  run(scontrol_update_node_argv(*node_name, *action, reason), {}, 15000,
      [callback = std::move(callback), node_name = *node_name, action = *action,
       reason](dojio::RingEngine& ring, Result<SubprocessResult> result) {
        Result<SubprocessResult> checked = require_success(std::move(result), "scontrol update node");
        if (!checked) {
          callback(ring, checked.error());
          return;
        }
        Json out = Json::object();
        out.set("node_name", Json::string(node_name));
        out.set("state", Json::string(action == NodeAction::Drain ? "drain" : "resume"));
        out.set("reason", Json::string(reason));
        out.set("result", Json::string(trim(checked->stdout_text)));
        callback(ring, std::move(out));
      });
}

} // namespace mhpc
