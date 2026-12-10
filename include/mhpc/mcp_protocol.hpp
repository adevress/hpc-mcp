#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <mhpc/error.hpp>
#include <mhpc/json.hpp>

namespace mhpc {

/// JSON-RPC 2.0 standard error codes used by the MCP endpoint.
inline constexpr std::int32_t k_jsonrpc_parse_error = -32700;
inline constexpr std::int32_t k_jsonrpc_invalid_request = -32600;
inline constexpr std::int32_t k_jsonrpc_method_not_found = -32601;
inline constexpr std::int32_t k_jsonrpc_invalid_params = -32602;
inline constexpr std::int32_t k_jsonrpc_internal_error = -32603;

/// One MCP tool definition advertised by `tools/list`.
struct McpToolDef {
  std::string name;
  std::string description;
  Json input_schema;
};

/// The MCP tools exposed by the server (read discovery + cluster control).
[[nodiscard]] const std::vector<McpToolDef>& mcp_tools();
[[nodiscard]] const McpToolDef* find_mcp_tool(std::string_view name);

/// Bit positions describing a connected executor's capabilities.
struct ExecutorSummaryFlag {
  static constexpr std::uint64_t k_slurm_available = 0;
  static constexpr std::uint64_t k_bwrap_available = 1;
  static constexpr std::uint64_t k_ping_ok = 2;
  static constexpr std::uint64_t k_count = 3;
};

/// Live connection state derived from the ping probe.
enum class ExecutorStatus : std::uint8_t {
  Connected = 0,
  Degraded = 1,
  Unreachable = 2,
};

[[nodiscard]] std::string_view executor_status_name(ExecutorStatus status) noexcept;

/// The server-side view of one connected executor.
struct ExecutorSummary {
  std::string executor_id;
  std::string name;
  std::string hostname;
  std::string username;
  std::string arch;
  std::string slurm_version;
  std::string bwrap_version;
  std::int64_t connected_since_ms = 0;
  std::int64_t last_ping_ms = 0;
  std::int64_t last_pong_ms = 0;
  std::int64_t ping_rtt_ms = -1;
  std::uint64_t missed_pings = 0;
  std::bitset<ExecutorSummaryFlag::k_count> flags{};

  [[nodiscard]] bool flag(std::uint64_t index) const noexcept { return flags.test(static_cast<std::size_t>(index)); }
  void set_flag(std::uint64_t index, bool value) noexcept { flags.set(static_cast<std::size_t>(index), value); }
};

/// Connection status from the ping bookkeeping: connected when the last probe
/// succeeded, unreachable after three consecutive misses.
[[nodiscard]] ExecutorStatus executor_status(const ExecutorSummary& summary) noexcept;

[[nodiscard]] Json executor_summary_to_json(const ExecutorSummary& summary);

/// One MCP Streamable-HTTP session.
struct McpSession {
  std::string id;
  std::string protocol_version;
  std::string client_name;
  std::int64_t created_ms = 0;
};

/// Bounded in-memory session store (the server is single-threaded).
class McpSessionStore {
public:
  [[nodiscard]] Result<McpSession> create(std::string protocol_version, std::string client_name);
  [[nodiscard]] const McpSession* get(std::string_view id) const noexcept;
  [[nodiscard]] bool remove(std::string_view id);
  [[nodiscard]] std::size_t size() const noexcept;

private:
  static constexpr std::size_t k_max_sessions = 128U;
  std::vector<McpSession> sessions_;
};

/// A parsed JSON-RPC 2.0 request.
struct JsonRpcRequest {
  std::string method;
  std::optional<Json> id;
  bool has_id = false;
  Json params;

  [[nodiscard]] bool is_notification() const noexcept { return !has_id; }
};

[[nodiscard]] Result<JsonRpcRequest> parse_jsonrpc_request(const Json& root);
[[nodiscard]] Json jsonrpc_result(const Json& id, Json result);
[[nodiscard]] Json jsonrpc_error(const Json& id, std::int32_t code, std::string message);

/// The `initialize` result payload.
[[nodiscard]] Json mcp_initialize_result(std::string_view server_version);
/// `tools/list` result payload.
[[nodiscard]] Json mcp_tools_list_result();
/// Wraps a structured tool result as {content:[{type:text,text}], isError:false}.
[[nodiscard]] Json mcp_tool_success(const Json& structured);
/// Wraps a tool execution failure the agent can read.
[[nodiscard]] Json mcp_tool_error(std::string_view message);

/// How the HTTP frontend must execute a `tools/call`.
enum class ToolPlanKind : std::uint8_t {
  LocalListExecutors = 0,
  Remote = 1,
};

struct ToolPlan {
  ToolPlanKind kind = ToolPlanKind::Remote;
  std::string tool_name;
  std::string rpc_method;
  Json rpc_params;
  std::string executor_id;
};

/// Resolves the tool call into either a local computation or an executor RPC.
[[nodiscard]] Result<ToolPlan> plan_tool_call(std::string_view tool, const Json& args,
                                              const std::vector<ExecutorSummary>& executors);

/// Millisecond wall clock, used for session/executor timestamps.
[[nodiscard]] std::int64_t now_ms();

} // namespace mhpc
