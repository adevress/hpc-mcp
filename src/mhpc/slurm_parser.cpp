#include <mhpc/slurm_parser.hpp>

#include <array>
#include <cctype>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhpc {

namespace {

constexpr std::string_view k_sinfo_partition_format =
    "PartitionName:|,Available:|,Time:|,Nodes:|,NodeAIOT:|,CPUsState:|,DefaultTime:|,MaxMemPerNode:|,Gres:|,";
constexpr std::string_view k_sinfo_node_format =
    "NodeHost:|,PartitionName:|,StateLong:|,CPUs:|,CPUsState:|,Memory:|,AllocMem:|,Gres:|,GresUsed:|,Features:|,";
constexpr std::string_view k_squeue_format =
    "JobID:|,Name:|,Partition:|,State:|,UserName:|,Account:|,QOS:|,NumNodes:|,NumTasks:|,NumCPUs:|,TimeUsed:|,"
    "TimeLimit:|,Reason:|,WorkDir:|,StdOut:|,StdErr:|,";

[[nodiscard]] bool is_identifier_char(char raw) {
  const auto byte = static_cast<unsigned char>(raw);
  if (std::isalnum(byte) != 0) {
    return true;
  }
  switch (raw) {
  case '_':
  case '.':
  case ':':
  case '@':
  case '/':
  case '-':
    return true;
  default:
    return false;
  }
}

[[nodiscard]] bool is_node_char(char raw) {
  const auto byte = static_cast<unsigned char>(raw);
  if (std::isalnum(byte) != 0) {
    return true;
  }
  return raw == '_' || raw == '.' || raw == '-';
}

/// Parses an "A/I/O/T" counter field into allocated/idle/other/total.
[[nodiscard]] std::array<std::uint64_t, 4> parse_state_counts(std::string_view value) {
  std::array<std::uint64_t, 4> counts{0, 0, 0, 0};
  const std::vector<std::string> parts = split_fields(value, '/');
  for (std::size_t index = 0; index < parts.size() && index < counts.size(); index += 1) {
    counts[index] = parse_u64_or(parts[index], 0);
  }
  return counts;
}

[[nodiscard]] std::map<std::string, std::string> parse_oneliner(std::string_view text) {
  std::map<std::string, std::string> fields;
  std::string key;
  std::string value;
  bool in_key = true;
  for (const char raw : text) {
    if (in_key && raw == '=') {
      in_key = false;
      continue;
    }
    if (!in_key && (raw == ' ' || raw == '\n' || raw == '\t' || raw == '\r')) {
      if (!key.empty()) {
        fields[key] = value;
      }
      key.clear();
      value.clear();
      in_key = true;
      continue;
    }
    if (in_key) {
      key.push_back(raw);
    } else {
      value.push_back(raw);
    }
  }
  if (!key.empty()) {
    fields[key] = value;
  }
  return fields;
}

} // namespace

std::vector<std::string> split_lines(std::string_view text) {
  std::vector<std::string> lines;
  std::string current;
  for (const char raw : text) {
    if (raw == '\n') {
      if (!current.empty()) {
        lines.push_back(std::move(current));
        current.clear();
      }
    } else if (raw != '\r') {
      current.push_back(raw);
    }
  }
  if (!current.empty()) {
    lines.push_back(std::move(current));
  }
  return lines;
}

std::vector<std::string> split_fields(std::string_view line, char delimiter) {
  std::vector<std::string> fields;
  std::string current;
  for (const char raw : line) {
    if (raw == delimiter) {
      fields.push_back(std::move(current));
      current.clear();
    } else {
      current.push_back(raw);
    }
  }
  fields.push_back(std::move(current));
  return fields;
}

std::string trim(std::string_view value) {
  std::size_t begin = 0;
  std::size_t end = value.size();
  while (begin < end && static_cast<unsigned char>(value[begin]) <= 0x20U) {
    begin += 1;
  }
  while (end > begin && static_cast<unsigned char>(value[end - 1U]) <= 0x20U) {
    end -= 1;
  }
  return std::string{value.substr(begin, end - begin)};
}

std::uint64_t parse_u64_or(std::string_view value, std::uint64_t fallback) {
  const std::string text = trim(value);
  if (text.empty()) {
    return fallback;
  }
  std::uint64_t result = 0;
  for (const char raw : text) {
    const auto byte = static_cast<unsigned char>(raw);
    if (byte < '0' || byte > '9') {
      return fallback;
    }
    result = result * 10U + static_cast<std::uint64_t>(byte - '0');
  }
  return result;
}

std::vector<std::string> parse_csv(std::string_view value) {
  std::vector<std::string> items;
  for (std::string& part : split_fields(value, ',')) {
    std::string cleaned = trim(part);
    if (!cleaned.empty() && cleaned != "(null)") {
      items.push_back(std::move(cleaned));
    }
  }
  return items;
}

std::vector<GpuSpec> parse_gres(std::string_view gres) {
  std::vector<GpuSpec> gpus;
  for (const std::string& entry : parse_csv(gres)) {
    const std::vector<std::string> parts = split_fields(entry, ':');
    if (parts.empty()) {
      continue;
    }
    if (parts[0] != "gpu") {
      continue;
    }
    GpuSpec spec{};
    if (parts.size() == 2U) {
      spec.type = "gpu";
      spec.count = parse_u64_or(parts[1], 0);
    } else if (parts.size() >= 3U) {
      spec.type = parts[1];
      spec.count = parse_u64_or(parts[parts.size() - 1U], 0);
    } else {
      spec.type = "gpu";
      spec.count = 1;
    }
    gpus.push_back(std::move(spec));
  }
  return gpus;
}

Result<std::vector<PartitionInfo>> parse_sinfo_partitions(std::string_view text) {
  std::vector<PartitionInfo> partitions;
  for (const std::string& line : split_lines(text)) {
    if (trim(line).empty()) {
      continue;
    }
    const std::vector<std::string> fields = split_fields(line, '|');
    if (fields.size() < 9U) {
      return make_error(ErrorOpcode::SlurmCommandFailed, "unexpected sinfo partition line: " + line);
    }
    PartitionInfo info{};
    info.name = trim(fields[0]);
    if (!info.name.empty() && info.name.back() == '*') {
      info.is_default = true;
      info.name.pop_back();
    }
    info.state = trim(fields[1]);
    info.time_limit = trim(fields[2]);
    info.nodes_total = parse_u64_or(fields[3], 0);
    // The A/I/O/T field already ends with the Total, so [3] is the total and
    // [2] is "other"; do not re-sum the four counters.
    const auto node_counts = parse_state_counts(fields[4]);
    info.nodes_allocated = node_counts[0];
    info.nodes_idle = node_counts[1];
    info.nodes_other = node_counts[2];
    const auto cpu_counts = parse_state_counts(fields[5]);
    info.cpus_allocated = cpu_counts[0];
    info.cpus_idle = cpu_counts[1];
    info.cpus_other = cpu_counts[2];
    info.cpus_total = cpu_counts[3];
    info.max_mem_per_node = trim(fields[7]);
    info.gres = trim(fields[8]);
    partitions.push_back(std::move(info));
  }
  return partitions;
}

Result<std::vector<NodeInfo>> parse_sinfo_nodes(std::string_view text) {
  std::vector<NodeInfo> nodes;
  for (const std::string& line : split_lines(text)) {
    if (trim(line).empty()) {
      continue;
    }
    const std::vector<std::string> fields = split_fields(line, '|');
    if (fields.size() < 10U) {
      return make_error(ErrorOpcode::SlurmCommandFailed, "unexpected sinfo node line: " + line);
    }
    NodeInfo info{};
    info.name = trim(fields[0]);
    info.partition = trim(fields[1]);
    info.state = trim(fields[2]);
    info.cpus_total = parse_u64_or(fields[3], 0);
    const auto cpu_counts = parse_state_counts(fields[4]);
    info.cpus_allocated = cpu_counts[0];
    info.cpus_idle = cpu_counts[1];
    info.cpus_other = cpu_counts[2];
    info.memory_mb = parse_u64_or(fields[5], 0);
    info.alloc_mem_mb = parse_u64_or(fields[6], 0);
    info.gres = trim(fields[7]);
    info.gres_used = trim(fields[8]);
    info.features = trim(fields[9]);
    nodes.push_back(std::move(info));
  }
  return nodes;
}

Result<NodeHardware> parse_scontrol_node(std::string_view text) {
  const std::map<std::string, std::string> fields = parse_oneliner(text);
  if (fields.find("NodeName") == fields.end() && fields.find("NodeHost") == fields.end()) {
    return make_error(ErrorOpcode::SlurmCommandFailed, "scontrol node output missing NodeName");
  }
  NodeHardware hardware{};
  const auto get = [&fields](std::string_view key) -> std::string {
    const auto iterator = fields.find(std::string{key});
    if (iterator == fields.end()) {
      return {};
    }
    return iterator->second;
  };
  hardware.node_name = get("NodeName");
  if (hardware.node_name.empty()) {
    hardware.node_name = get("NodeHost");
  }
  hardware.arch = get("Arch");
  hardware.os = get("OS");
  hardware.state = get("State");
  hardware.sockets = parse_u64_or(get("Sockets"), 0);
  hardware.cores_per_socket = parse_u64_or(get("CoresPerSocket"), 0);
  hardware.threads_per_core = parse_u64_or(get("ThreadsPerCore"), 0);
  hardware.cpus_total = parse_u64_or(get("CPUTot"), 0);
  hardware.cpus_alloc = parse_u64_or(get("CPUAlloc"), 0);
  hardware.memory_mb = parse_u64_or(get("RealMemory"), 0);
  hardware.alloc_mem_mb = parse_u64_or(get("AllocMem"), 0);
  hardware.free_mem_mb = parse_u64_or(get("FreeMem"), 0);
  hardware.gres = get("Gres");
  hardware.cfg_tres = get("CfgTRES");
  hardware.alloc_tres = get("AllocTRES");
  hardware.gpus = parse_gres(hardware.gres);
  hardware.features = parse_csv(get("AvailableFeatures"));
  const std::vector<std::string> active = parse_csv(get("ActiveFeatures"));
  hardware.features.insert(hardware.features.end(), active.begin(), active.end());
  hardware.partitions = parse_csv(get("Partitions"));
  for (const std::string& feature : hardware.features) {
    std::string lowered;
    lowered.reserve(feature.size());
    for (const char raw : feature) {
      lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(raw))));
    }
    if (lowered.find("ib") != std::string::npos || lowered.find("roce") != std::string::npos ||
        lowered.find("opa") != std::string::npos || lowered.find("slingshot") != std::string::npos ||
        lowered.find("gbe") != std::string::npos || lowered.find("hdr") != std::string::npos ||
        lowered.find("ndr") != std::string::npos) {
      hardware.nics.push_back(feature);
    }
  }
  return hardware;
}

Result<std::vector<JobInfo>> parse_squeue(std::string_view text) {
  std::vector<JobInfo> jobs;
  for (const std::string& line : split_lines(text)) {
    if (trim(line).empty()) {
      continue;
    }
    const std::vector<std::string> fields = split_fields(line, '|');
    if (fields.size() < 16U) {
      return make_error(ErrorOpcode::SlurmCommandFailed, "unexpected squeue line: " + line);
    }
    if (trim(fields[0]) == "JOBID") {
      continue; // tolerate a header row
    }
    JobInfo info{};
    info.job_id = trim(fields[0]);
    info.name = trim(fields[1]);
    info.partition = trim(fields[2]);
    info.state = trim(fields[3]);
    info.user = trim(fields[4]);
    info.account = trim(fields[5]);
    info.qos = trim(fields[6]);
    info.nodes = parse_u64_or(fields[7], 0);
    info.ntasks = parse_u64_or(fields[8], 0);
    info.cpus = parse_u64_or(fields[9], 0);
    info.time_used = trim(fields[10]);
    info.time_limit = trim(fields[11]);
    info.reason = trim(fields[12]);
    info.work_dir = trim(fields[13]);
    info.stdout_path = trim(fields[14]);
    info.stderr_path = trim(fields[15]);
    info.source = "squeue";
    jobs.push_back(std::move(info));
  }
  return jobs;
}

Result<JobInfo> parse_scontrol_job(std::string_view text) {
  const std::map<std::string, std::string> fields = parse_oneliner(text);
  if (fields.find("JobId") == fields.end() && fields.find("JobID") == fields.end()) {
    return make_error(ErrorOpcode::NotFound, "scontrol job output missing JobId");
  }
  JobInfo info{};
  const auto get = [&fields](std::string_view key) -> std::string {
    const auto iterator = fields.find(std::string{key});
    if (iterator == fields.end()) {
      return {};
    }
    return iterator->second;
  };
  info.job_id = get("JobId");
  if (info.job_id.empty()) {
    info.job_id = get("JobID");
  }
  info.name = get("JobName");
  info.partition = get("Partition");
  info.state = get("JobState");
  info.account = get("Account");
  info.qos = get("QOS");
  info.reason = get("Reason");
  info.nodes = parse_u64_or(get("NumNodes"), 0);
  info.ntasks = parse_u64_or(get("NumTasks"), 0);
  info.cpus = parse_u64_or(get("NumCPUs"), 0);
  info.work_dir = get("WorkDir");
  info.stdout_path = get("StdOut");
  info.stderr_path = get("StdErr");
  info.time_limit = get("TimeLimit");
  info.time_used = get("RunTime");
  info.submit_time = get("SubmitTime");
  info.start_time = get("StartTime");
  info.end_time = get("EndTime");
  info.exit_code = get("ExitCode");
  info.source = "scontrol";
  return info;
}

Result<JobInfo> parse_sacct(std::string_view text) {
  for (const std::string& line : split_lines(text)) {
    const std::string cleaned = trim(line);
    if (cleaned.empty()) {
      continue;
    }
    const std::vector<std::string> fields = split_fields(cleaned, '|');
    if (fields.size() < 14U) {
      continue;
    }
    // Skip the .batch / .extern child rows of sacct.
    const std::string job_id = trim(fields[0]);
    if (job_id.find('.') != std::string::npos) {
      continue;
    }
    JobInfo info{};
    info.job_id = job_id;
    info.name = trim(fields[1]);
    info.partition = trim(fields[2]);
    info.account = trim(fields[3]);
    info.qos = trim(fields[4]);
    info.state = trim(fields[5]);
    info.exit_code = trim(fields[6]);
    info.time_used = trim(fields[7]);
    info.time_limit = trim(fields[8]);
    info.nodes = parse_u64_or(fields[9], 0);
    info.cpus = parse_u64_or(fields[10], 0);
    info.work_dir = trim(fields[11]);
    info.stdout_path = trim(fields[12]);
    info.stderr_path = trim(fields[13]);
    info.source = "sacct";
    return info;
  }
  return make_error(ErrorOpcode::NotFound, "no matching job in sacct output");
}

Result<JobSubmitResult> parse_sbatch_output(std::string_view text) {
  const std::string cleaned = trim(text);
  if (cleaned.empty()) {
    return make_error(ErrorOpcode::SlurmCommandFailed, "empty sbatch output");
  }
  JobSubmitResult result{};
  const std::vector<std::string> parts = split_fields(cleaned, ';');
  result.job_id = trim(parts[0]);
  if (!result.job_id.empty() && result.job_id.back() == '+') {
    result.job_id.pop_back();
  }
  if (!result.job_id.empty() && result.job_id.find(' ') != std::string::npos) {
    result.job_id = split_fields(result.job_id, ' ')[0];
  }
  Status valid = validate_job_id(result.job_id);
  if (!valid) {
    return make_error(ErrorOpcode::SlurmCommandFailed, "unexpected sbatch output: " + cleaned);
  }
  if (parts.size() >= 2U) {
    result.cluster = trim(parts[1]);
  }
  return result;
}

std::string parse_slurm_version(std::string_view text) {
  // "slurm 24.05.1" -> "24.05.1"
  for (const std::string& line : split_lines(text)) {
    const std::vector<std::string> words = split_fields(trim(line), ' ');
    if (words.size() >= 2U && words[0].find("slurm") != std::string::npos) {
      return words[1];
    }
  }
  return trim(text);
}

std::vector<std::string> sinfo_partitions_argv() {
  return {"sinfo", "-h", std::string{"--Format="} + std::string{k_sinfo_partition_format}};
}

std::vector<std::string> sinfo_nodes_argv() {
  return {"sinfo", "-h", "-N", std::string{"--Format="} + std::string{k_sinfo_node_format}};
}

std::vector<std::string> scontrol_node_argv(std::string_view node_name) {
  return {"scontrol", "show", "node", "--oneliner", std::string{node_name}};
}

std::vector<std::string> squeue_argv(bool all_users, std::string_view partition) {
  std::vector<std::string> argv{"squeue", "-h"};
  if (all_users) {
    argv.emplace_back("-a");
  }
  if (!partition.empty()) {
    argv.emplace_back("-p");
    argv.emplace_back(partition);
  }
  argv.emplace_back(std::string{"--Format="} + std::string{k_squeue_format});
  return argv;
}

std::vector<std::string> scontrol_job_argv(std::string_view job_id) {
  return {"scontrol", "show", "job", "--oneliner", std::string{job_id}};
}

std::vector<std::string> sacct_job_argv(std::string_view job_id) {
  return {"sacct", "--noheader", "--parsable2", "--jobs=" + std::string{job_id},
          "--format=JobID,JobName,Partition,Account,QOS,State,ExitCode,Elapsed,Timelimit,NNodes,NCPUS,WorkDir,StdOut,"
          "StdErr"};
}

std::vector<std::string> sinfo_version_argv() { return {"sinfo", "--version"}; }

std::vector<std::string> scancel_argv(std::string_view job_id) { return {"scancel", std::string{job_id}}; }

std::vector<std::string> scontrol_hold_argv(std::string_view job_id) {
  return {"scontrol", "hold", std::string{job_id}};
}

std::vector<std::string> scontrol_release_argv(std::string_view job_id) {
  return {"scontrol", "release", std::string{job_id}};
}

std::vector<std::string> scontrol_update_node_argv(std::string_view node_name, NodeAction action,
                                                   std::string_view reason) {
  std::vector<std::string> argv{"scontrol", "update", "NodeName=" + std::string{node_name},
                                action == NodeAction::Drain ? "State=DRAIN" : "State=RESUME"};
  if (!reason.empty()) {
    argv.push_back("Reason=" + std::string{reason});
  }
  return argv;
}

Result<NodeAction> parse_node_action(std::string_view text) {
  std::string lowered;
  lowered.reserve(text.size());
  for (const char raw : trim(text)) {
    if (raw >= 'A' && raw <= 'Z') {
      lowered.push_back(static_cast<char>(raw - 'A' + 'a'));
    } else {
      lowered.push_back(raw);
    }
  }
  if (lowered == "drain") {
    return NodeAction::Drain;
  }
  if (lowered == "resume") {
    return NodeAction::Resume;
  }
  return make_error(ErrorOpcode::InvalidArgument, "node action must be 'drain' or 'resume'");
}

std::vector<std::string> sbatch_argv(const JobSubmitSpec& spec) {
  std::vector<std::string> argv{"sbatch", "--parsable"};
  if (!spec.name.empty()) {
    argv.emplace_back("-J");
    argv.emplace_back(spec.name);
  }
  if (spec.ntasks.has_value()) {
    argv.emplace_back("-n");
    argv.emplace_back(std::to_string(*spec.ntasks));
  }
  if (spec.nodes.has_value()) {
    argv.emplace_back("-N");
    argv.emplace_back(std::to_string(*spec.nodes));
  }
  if (spec.flag(JobSubmitFlag::k_exclusive)) {
    argv.emplace_back("--exclusive");
  }
  if (!spec.partition.empty()) {
    argv.emplace_back("-p");
    argv.emplace_back(spec.partition);
  }
  if (!spec.qos.empty()) {
    argv.emplace_back("-q");
    argv.emplace_back(spec.qos);
  }
  if (!spec.account.empty()) {
    argv.emplace_back("-A");
    argv.emplace_back(spec.account);
  }
  if (spec.cpus_per_task.has_value()) {
    argv.emplace_back("-c");
    argv.emplace_back(std::to_string(*spec.cpus_per_task));
  }
  if (!spec.mem.empty()) {
    argv.emplace_back("--mem=" + spec.mem);
  }
  if (!spec.gres.empty()) {
    argv.emplace_back("--gres=" + spec.gres);
  }
  if (!spec.time_limit.empty()) {
    argv.emplace_back("-t");
    argv.emplace_back(spec.time_limit);
  }
  if (!spec.working_dir.empty()) {
    argv.emplace_back("-D");
    argv.emplace_back(spec.working_dir);
  }
  if (!spec.output_path.empty()) {
    argv.emplace_back("-o");
    argv.emplace_back(spec.output_path);
  }
  if (!spec.error_path.empty()) {
    argv.emplace_back("-e");
    argv.emplace_back(spec.error_path);
  }
  return argv;
}

Status validate_job_id(std::string_view job_id) {
  if (job_id.empty() || job_id.size() > 64U) {
    return make_error(ErrorOpcode::InvalidArgument, "invalid job id");
  }
  bool seen_separator = false;
  bool digit_since_separator = false;
  for (const char raw : job_id) {
    const auto byte = static_cast<unsigned char>(raw);
    if (byte >= '0' && byte <= '9') {
      digit_since_separator = true;
      continue;
    }
    if (raw == '_' && !seen_separator && digit_since_separator) {
      seen_separator = true;
      digit_since_separator = false;
      continue;
    }
    return make_error(ErrorOpcode::InvalidArgument, "invalid job id");
  }
  if (!digit_since_separator) {
    return make_error(ErrorOpcode::InvalidArgument, "invalid job id");
  }
  return {};
}

Status validate_identifier(std::string_view value, std::string_view field) {
  if (value.empty() || value.size() > 128U) {
    return make_error(ErrorOpcode::InvalidArgument, std::string{field} + " is empty or too long");
  }
  if (value.front() == '-') {
    return make_error(ErrorOpcode::InvalidArgument, std::string{field} + " must not start with '-'");
  }
  for (const char raw : value) {
    if (!is_identifier_char(raw)) {
      return make_error(ErrorOpcode::InvalidArgument, std::string{field} + " contains forbidden characters");
    }
  }
  return {};
}

Status validate_node_name(std::string_view value) {
  if (value.empty() || value.size() > 128U) {
    return make_error(ErrorOpcode::InvalidArgument, "invalid node name");
  }
  for (const char raw : value) {
    if (!is_node_char(raw)) {
      return make_error(ErrorOpcode::InvalidArgument, "invalid node name");
    }
  }
  return {};
}

Status validate_reason(std::string_view reason) {
  if (reason.size() > 256U) {
    return make_error(ErrorOpcode::InvalidArgument, "drain reason is too long");
  }
  for (const char raw : reason) {
    const auto byte = static_cast<unsigned char>(raw);
    if (byte < 0x20U || byte == 0x7FU) {
      return make_error(ErrorOpcode::InvalidArgument, "drain reason contains control characters");
    }
  }
  return {};
}

Status validate_submit_spec(const JobSubmitSpec& spec) {
  if (spec.script.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "job script is empty");
  }
  if (!spec.name.empty()) {
    Status status = validate_identifier(spec.name, "job name");
    if (!status) {
      return status;
    }
  }
  if (!spec.partition.empty()) {
    Status status = validate_identifier(spec.partition, "partition");
    if (!status) {
      return status;
    }
  }
  if (!spec.account.empty()) {
    Status status = validate_identifier(spec.account, "account");
    if (!status) {
      return status;
    }
  }
  if (!spec.qos.empty()) {
    Status status = validate_identifier(spec.qos, "qos");
    if (!status) {
      return status;
    }
  }
  if (!spec.mem.empty()) {
    const std::vector<std::string> parts = split_fields(spec.mem, ' ');
    for (const std::string& part : parts) {
      if (part.empty()) {
        continue;
      }
      std::size_t digits = 0;
      while (digits < part.size() && part[digits] >= '0' && part[digits] <= '9') {
        digits += 1;
      }
      if (digits == 0) {
        return make_error(ErrorOpcode::InvalidArgument, "invalid --mem value");
      }
      for (std::size_t index = digits; index < part.size(); index += 1) {
        const char suffix = part[index];
        if (suffix != 'K' && suffix != 'M' && suffix != 'G' && suffix != 'T' && suffix != 'P') {
          return make_error(ErrorOpcode::InvalidArgument, "invalid --mem suffix");
        }
      }
    }
  }
  if (!spec.time_limit.empty()) {
    for (const char raw : spec.time_limit) {
      const auto byte = static_cast<unsigned char>(raw);
      if ((byte < '0' || byte > '9') && raw != '-' && raw != ':') {
        return make_error(ErrorOpcode::InvalidArgument, "invalid time limit");
      }
    }
  }
  if (!spec.gres.empty()) {
    for (const char raw : spec.gres) {
      const auto byte = static_cast<unsigned char>(raw);
      if (std::isalnum(byte) == 0 && raw != '_' && raw != ':' && raw != ',' && raw != '-') {
        return make_error(ErrorOpcode::InvalidArgument, "invalid --gres value");
      }
    }
  }
  if (spec.ntasks.has_value() && *spec.ntasks <= 0) {
    return make_error(ErrorOpcode::InvalidArgument, "ntasks must be positive");
  }
  if (spec.nodes.has_value() && *spec.nodes <= 0) {
    return make_error(ErrorOpcode::InvalidArgument, "nodes must be positive");
  }
  if (spec.cpus_per_task.has_value() && *spec.cpus_per_task <= 0) {
    return make_error(ErrorOpcode::InvalidArgument, "cpus_per_task must be positive");
  }
  return {};
}

} // namespace mhpc
