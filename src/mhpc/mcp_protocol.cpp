#include <mhpc/mcp_protocol.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mhpc/crypto_token.hpp>
#include <mhpc/version.hpp>

namespace mhpc {

namespace {

[[nodiscard]] Json property(std::string type, std::string description) {
  Json schema = Json::object();
  schema.set("type", Json::string(std::move(type)));
  schema.set("description", Json::string(std::move(description)));
  return schema;
}

[[nodiscard]] Json integer_property(std::string description) { return property("integer", std::move(description)); }

[[nodiscard]] Json boolean_property(std::string description) { return property("boolean", std::move(description)); }

[[nodiscard]] Json string_property(std::string description) { return property("string", std::move(description)); }

[[nodiscard]] Json object_schema(std::vector<std::pair<std::string, Json>> properties,
                                 std::initializer_list<const char*> required) {
  Json schema = Json::object();
  schema.set("type", Json::string("object"));
  Json properties_json = Json::object();
  for (auto& entry : properties) {
    properties_json.set(std::move(entry.first), std::move(entry.second));
  }
  schema.set("properties", std::move(properties_json));
  Json required_json = Json::array();
  for (const char* name : required) {
    required_json.push_back(Json::string(name));
  }
  schema.set("required", std::move(required_json));
  schema.set("additionalProperties", Json::boolean(false));
  return schema;
}

[[nodiscard]] Json executor_id_property() {
  return string_property("Target executor id (optional when a single executor is connected)");
}

[[nodiscard]] std::vector<McpToolDef> build_tools() {
  std::vector<McpToolDef> tools;

  tools.push_back(
      McpToolDef{"cluster_list_executors", "List the executors connected to this mhpc server.", object_schema({}, {})});

  tools.push_back(McpToolDef{"executor_get_host_info",
                             "Live CPU, memory, load, architecture and OS view of the executor login node.",
                             object_schema({{"executor_id", executor_id_property()}}, {})});

  tools.push_back(McpToolDef{"slurm_get_cluster_overview",
                             "Summarize the Slurm cluster: partitions, node occupancy and the caller's jobs.",
                             object_schema({{"executor_id", executor_id_property()}}, {})});

  tools.push_back(McpToolDef{"slurm_list_partitions", "List Slurm partitions / queues with occupancy and limits.",
                             object_schema({{"executor_id", executor_id_property()}}, {})});

  tools.push_back(McpToolDef{"slurm_list_nodes", "List Slurm nodes with state, CPUs, memory and GRES.",
                             object_schema({{"executor_id", executor_id_property()},
                                            {"partition", string_property("Restrict to one partition")},
                                            {"state", string_property("Restrict to one node state")}},
                                           {})});

  tools.push_back(McpToolDef{
      "slurm_get_node_hardware", "Detailed hardware of one node (CPU, memory, GPUs, NICs, features).",
      object_schema({{"executor_id", executor_id_property()}, {"node_name", string_property("Node hostname")}},
                    {"node_name"})});

  tools.push_back(
      McpToolDef{"slurm_submit_job", "Submit a batch script through sbatch (optionally wrapped in the sandbox).",
                 object_schema({{"executor_id", executor_id_property()},
                                {"script", string_property("Batch script content")},
                                {"name", string_property("Job name (-J)")},
                                {"ntasks", integer_property("Number of tasks (-n)")},
                                {"nodes", integer_property("Number of nodes (-N)")},
                                {"exclusive", boolean_property("Request exclusive nodes (--exclusive)")},
                                {"partition", string_property("Partition (-p)")},
                                {"qos", string_property("QOS (-q)")},
                                {"account", string_property("Account (-A)")},
                                {"cpus_per_task", integer_property("CPUs per task (-c)")},
                                {"mem", string_property("Memory (--mem)")},
                                {"gres", string_property("Generic resources (--gres)")},
                                {"time_limit", string_property("Time limit (-t)")},
                                {"working_dir", string_property("Working directory (-D)")},
                                {"output_path", string_property("stdout path (-o)")},
                                {"error_path", string_property("stderr path (-e)")},
                                {"sandbox_wrap", boolean_property("Wrap the script in the operator sandbox")}},
                               {"script"})});

  tools.push_back(McpToolDef{"slurm_list_jobs", "List active Slurm jobs visible to the executor user.",
                             object_schema({{"executor_id", executor_id_property()},
                                            {"all_users", boolean_property("List every user's jobs")},
                                            {"partition", string_property("Restrict to one partition")}},
                                           {})});

  tools.push_back(
      McpToolDef{"slurm_get_job", "Detailed status of one job (scontrol, falling back to sacct).",
                 object_schema({{"executor_id", executor_id_property()}, {"job_id", string_property("Slurm job id")}},
                               {"job_id"})});

  tools.push_back(
      McpToolDef{"slurm_get_job_logs", "Read the stdout/stderr of a job inside the sandbox.",
                 object_schema({{"executor_id", executor_id_property()},
                                {"job_id", string_property("Slurm job id")},
                                {"stream", string_property("stdout or stderr")},
                                {"tail_lines", integer_property("Return only the last N lines")},
                                {"offset_bytes", integer_property("Byte offset to read from")},
                                {"max_bytes", integer_property("Maximum bytes to return (capped at 1 MiB)")}},
                               {"job_id"})});

  tools.push_back(
      McpToolDef{"slurm_cancel_job", "Cancel one job (scancel).",
                 object_schema({{"executor_id", executor_id_property()}, {"job_id", string_property("Slurm job id")}},
                               {"job_id"})});

  tools.push_back(
      McpToolDef{"slurm_hold_job", "Hold a pending/running job (scontrol hold).",
                 object_schema({{"executor_id", executor_id_property()}, {"job_id", string_property("Slurm job id")}},
                               {"job_id"})});

  tools.push_back(
      McpToolDef{"slurm_release_job", "Release a held job (scontrol release).",
                 object_schema({{"executor_id", executor_id_property()}, {"job_id", string_property("Slurm job id")}},
                               {"job_id"})});

  tools.push_back(McpToolDef{"slurm_update_node", "Drain or resume one compute node (scontrol update).",
                             object_schema({{"executor_id", executor_id_property()},
                                            {"node_name", string_property("Node hostname")},
                                            {"action", string_property("drain or resume")},
                                            {"reason", string_property("Drain reason (optional)")}},
                                           {"node_name", "action"})});

  tools.push_back(McpToolDef{"sandbox_get_policy", "Return the active sandbox policy of the executor.",
                             object_schema({{"executor_id", executor_id_property()}}, {})});

  tools.push_back(McpToolDef{
      "sandbox_fs_list", "List a directory inside the sandbox (defaults to the working directory).",
      object_schema({{"executor_id", executor_id_property()}, {"path", string_property("Directory path")}}, {})});

  tools.push_back(
      McpToolDef{"sandbox_fs_read", "Read a file inside the sandbox.",
                 object_schema({{"executor_id", executor_id_property()},
                                {"path", string_property("File path")},
                                {"offset_bytes", integer_property("Byte offset to read from")},
                                {"max_bytes", integer_property("Maximum bytes to return (capped at 1 MiB)")}},
                               {"path"})});

  tools.push_back(McpToolDef{"sandbox_fs_write", "Write a file inside the sandbox.",
                             object_schema({{"executor_id", executor_id_property()},
                                            {"path", string_property("File path")},
                                            {"content", string_property("File content (UTF-8)")},
                                            {"create_parents", boolean_property("Create missing parent directories")}},
                                           {"path", "content"})});

  return tools;
}

[[nodiscard]] std::string_view rpc_method_for_tool(std::string_view tool) {
  if (tool == "slurm_get_cluster_overview") {
    return "slurm.overview";
  }
  if (tool == "slurm_list_partitions") {
    return "slurm.list_partitions";
  }
  if (tool == "slurm_list_nodes") {
    return "slurm.list_nodes";
  }
  if (tool == "slurm_get_node_hardware") {
    return "slurm.get_node_hardware";
  }
  if (tool == "slurm_submit_job") {
    return "slurm.submit_job";
  }
  if (tool == "slurm_list_jobs") {
    return "slurm.list_jobs";
  }
  if (tool == "slurm_get_job") {
    return "slurm.get_job";
  }
  if (tool == "slurm_get_job_logs") {
    return "slurm.get_job_logs";
  }
  if (tool == "slurm_cancel_job") {
    return "slurm.cancel_job";
  }
  if (tool == "slurm_hold_job") {
    return "slurm.hold_job";
  }
  if (tool == "slurm_release_job") {
    return "slurm.release_job";
  }
  if (tool == "slurm_update_node") {
    return "slurm.update_node";
  }
  if (tool == "executor_get_host_info") {
    return "host.info";
  }
  if (tool == "sandbox_get_policy") {
    return "sandbox.get_policy";
  }
  if (tool == "sandbox_fs_list") {
    return "fs.list";
  }
  if (tool == "sandbox_fs_read") {
    return "fs.read";
  }
  if (tool == "sandbox_fs_write") {
    return "fs.write";
  }
  return {};
}

[[nodiscard]] Json strip_executor_id(const Json& args) {
  if (!args.is_object()) {
    return Json::object();
  }
  Json out = Json::object();
  const auto& keys = args.object_keys();
  const auto& values = args.object_values();
  for (std::size_t index = 0; index < keys.size(); index += 1) {
    if (keys[index] == "executor_id") {
      continue;
    }
    out.set(keys[index], values[index]);
  }
  return out;
}

} // namespace

const std::vector<McpToolDef>& mcp_tools() {
  static const std::vector<McpToolDef> tools = build_tools();
  return tools;
}

const McpToolDef* find_mcp_tool(std::string_view name) {
  for (const McpToolDef& tool : mcp_tools()) {
    if (tool.name == name) {
      return &tool;
    }
  }
  return nullptr;
}

Json executor_summary_to_json(const ExecutorSummary& summary) {
  Json out = Json::object();
  out.set("executor_id", Json::string(summary.executor_id));
  out.set("name", Json::string(summary.name));
  out.set("hostname", Json::string(summary.hostname));
  out.set("username", Json::string(summary.username));
  out.set("arch", Json::string(summary.arch));
  out.set("slurm_available", Json::boolean(summary.flag(ExecutorSummaryFlag::k_slurm_available)));
  out.set("slurm_version", Json::string(summary.slurm_version));
  out.set("bwrap_available", Json::boolean(summary.flag(ExecutorSummaryFlag::k_bwrap_available)));
  out.set("bwrap_version", Json::string(summary.bwrap_version));
  out.set("connected_since_ms", Json::integer(summary.connected_since_ms));
  out.set("status", Json::string(std::string{executor_status_name(executor_status(summary))}));
  out.set("last_ping_ms", Json::integer(summary.last_ping_ms));
  out.set("last_pong_ms", Json::integer(summary.last_pong_ms));
  out.set("ping_rtt_ms", Json::integer(summary.ping_rtt_ms));
  out.set("missed_pings", Json::integer(static_cast<std::int64_t>(summary.missed_pings)));
  return out;
}

ExecutorStatus executor_status(const ExecutorSummary& summary) noexcept {
  if (summary.missed_pings == 0U && summary.flag(ExecutorSummaryFlag::k_ping_ok)) {
    return ExecutorStatus::Connected;
  }
  if (summary.missed_pings >= 3U) {
    return ExecutorStatus::Unreachable;
  }
  return ExecutorStatus::Degraded;
}

std::string_view executor_status_name(ExecutorStatus status) noexcept {
  switch (status) {
  case ExecutorStatus::Connected:
    return "connected";
  case ExecutorStatus::Degraded:
    return "degraded";
  case ExecutorStatus::Unreachable:
    return "unreachable";
  }
  return "unknown";
}

Result<McpSession> McpSessionStore::create(std::string protocol_version, std::string client_name) {
  Result<std::string> id = generate_token(16U);
  if (!id) {
    return id.error();
  }
  if (sessions_.size() >= k_max_sessions) {
    sessions_.erase(sessions_.begin());
  }
  McpSession session{};
  session.id = std::move(*id);
  session.protocol_version = std::move(protocol_version);
  session.client_name = std::move(client_name);
  session.created_ms = now_ms();
  sessions_.push_back(session);
  return session;
}

const McpSession* McpSessionStore::get(std::string_view id) const noexcept {
  for (const McpSession& session : sessions_) {
    if (session.id == id) {
      return &session;
    }
  }
  return nullptr;
}

bool McpSessionStore::remove(std::string_view id) {
  for (auto iterator = sessions_.begin(); iterator != sessions_.end(); iterator += 1) {
    if (iterator->id == id) {
      sessions_.erase(iterator);
      return true;
    }
  }
  return false;
}

std::size_t McpSessionStore::size() const noexcept { return sessions_.size(); }

Result<JsonRpcRequest> parse_jsonrpc_request(const Json& root) {
  if (!root.is_object()) {
    return make_error(ErrorOpcode::ProtocolError, "JSON-RPC request must be an object");
  }
  const std::optional<std::string_view> version = root.string_at("jsonrpc");
  if (!version.has_value() || *version != "2.0") {
    return make_error(ErrorOpcode::ProtocolError, "missing jsonrpc 2.0");
  }
  const std::optional<std::string_view> method = root.string_at("method");
  if (!method.has_value() || method->empty()) {
    return make_error(ErrorOpcode::ProtocolError, "missing method");
  }
  JsonRpcRequest request{};
  request.method = std::string{*method};
  if (const Json* id = root.find("id"); id != nullptr) {
    request.id = *id;
    request.has_id = true;
  }
  if (const Json* params = root.find("params"); params != nullptr) {
    request.params = *params;
  }
  return request;
}

Json jsonrpc_result(const Json& id, Json result) {
  Json out = Json::object();
  out.set("jsonrpc", Json::string("2.0"));
  out.set("id", id);
  out.set("result", std::move(result));
  return out;
}

Json jsonrpc_error(const Json& id, std::int32_t code, std::string message) {
  Json error = Json::object();
  error.set("code", Json::integer(code));
  error.set("message", Json::string(std::move(message)));
  Json out = Json::object();
  out.set("jsonrpc", Json::string("2.0"));
  out.set("id", id);
  out.set("error", std::move(error));
  return out;
}

Json mcp_initialize_result(std::string_view server_version) {
  Json capabilities = Json::object();
  Json tool_capabilities = Json::object();
  tool_capabilities.set("listChanged", Json::boolean(false));
  capabilities.set("tools", std::move(tool_capabilities));
  Json server_info = Json::object();
  server_info.set("name", Json::string("mhpc"));
  server_info.set("version", Json::string(std::string{server_version}));
  Json out = Json::object();
  out.set("protocolVersion", Json::string("2025-03-26"));
  out.set("capabilities", std::move(capabilities));
  out.set("serverInfo", std::move(server_info));
  return out;
}

Json mcp_tools_list_result() {
  Json list = Json::array();
  for (const McpToolDef& tool : mcp_tools()) {
    Json entry = Json::object();
    entry.set("name", Json::string(tool.name));
    entry.set("description", Json::string(tool.description));
    entry.set("inputSchema", tool.input_schema);
    list.push_back(std::move(entry));
  }
  Json out = Json::object();
  out.set("tools", std::move(list));
  return out;
}

Json mcp_tool_success(const Json& structured) {
  Json content_entry = Json::object();
  content_entry.set("type", Json::string("text"));
  content_entry.set("text", Json::string(structured.dump(2U)));
  Json content = Json::array();
  content.push_back(std::move(content_entry));
  Json out = Json::object();
  out.set("content", std::move(content));
  out.set("structuredContent", structured);
  out.set("isError", Json::boolean(false));
  return out;
}

Json mcp_tool_error(std::string_view message) {
  Json content_entry = Json::object();
  content_entry.set("type", Json::string("text"));
  content_entry.set("text", Json::string(std::string{message}));
  Json content = Json::array();
  content.push_back(std::move(content_entry));
  Json out = Json::object();
  out.set("content", std::move(content));
  out.set("isError", Json::boolean(true));
  return out;
}

Result<ToolPlan> plan_tool_call(std::string_view tool, const Json& args,
                                const std::vector<ExecutorSummary>& executors) {
  if (find_mcp_tool(tool) == nullptr) {
    return make_error(ErrorOpcode::InvalidArgument, "unknown tool: " + std::string{tool});
  }
  if (tool == "cluster_list_executors") {
    ToolPlan plan{};
    plan.kind = ToolPlanKind::LocalListExecutors;
    plan.tool_name = std::string{tool};
    return plan;
  }
  const std::string_view rpc_method = rpc_method_for_tool(tool);
  if (rpc_method.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "tool has no RPC binding: " + std::string{tool});
  }

  std::string executor_id;
  if (args.is_object()) {
    const std::optional<std::string_view> requested = args.string_at("executor_id");
    if (requested.has_value() && !requested->empty()) {
      executor_id = std::string{*requested};
    }
  }
  if (executor_id.empty()) {
    if (executors.size() == 1U) {
      executor_id = executors.front().executor_id;
    } else if (executors.empty()) {
      return make_error(ErrorOpcode::NotFound, "no executor is connected; start `mhpc executor` first");
    } else {
      return make_error(ErrorOpcode::InvalidArgument,
                        "several executors are connected; pass executor_id (see cluster_list_executors)");
    }
  }

  ToolPlan plan{};
  plan.kind = ToolPlanKind::Remote;
  plan.tool_name = std::string{tool};
  plan.rpc_method = std::string{rpc_method};
  plan.rpc_params = strip_executor_id(args);
  plan.executor_id = std::move(executor_id);
  return plan;
}

std::int64_t now_ms() {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

} // namespace mhpc
