#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mhpc/error.hpp>
#include <mhpc/json.hpp>

namespace mhpc {

/// Operator-defined submission profile associated with one executor: the default
/// Slurm placement of the jobs it receives plus the workdir prefixes the
/// executor may touch.
struct ExecutorProfile {
  std::string name;
  std::string description;
  std::string partition;
  std::string account;
  std::string qos;
  std::vector<std::string> workdir_prefixes;
};

/// JSON representation used by the executor RPC and the WebGUI forms.
[[nodiscard]] Json profile_to_json(const ExecutorProfile& profile);
/// Parses a profile, overriding only the fields present in `value`.
[[nodiscard]] Result<ExecutorProfile> profile_from_json(const Json& value, const ExecutorProfile& base);

/// Splits a textarea/comma separated list into workdir prefixes (normalized).
[[nodiscard]] Result<std::vector<std::string>> split_workdir_prefixes(std::string_view text);

/// Validates and normalizes one absolute workdir prefix (`/a/b`, no `..`, no
/// trailing slash). Returns the canonical prefix.
[[nodiscard]] Result<std::string> normalize_workdir_prefix(std::string_view prefix);

/// True when `path` equals `prefix` or lives below it.
[[nodiscard]] bool path_has_prefix(std::string_view path, std::string_view prefix) noexcept;

/// Checks a requested path against the profile workdir prefixes. An empty prefix
/// list means unrestricted; an empty path is resolved by the executor and is
/// therefore always accepted.
[[nodiscard]] Status check_workdir_prefixes(const std::vector<std::string>& prefixes, std::string_view path);

/// Applies the profile to a planned MCP tool call: fills the default Slurm
/// placement of `slurm_submit_job` and enforces the workdir prefixes on every
/// path-carrying tool.
[[nodiscard]] Status apply_profile_to_tool_call(std::string_view tool, const ExecutorProfile& profile, Json& params);

/// One MCP access token. It binds an opaque secret to a set of executors (or to
/// every executor, including the ones that connect later).
struct McpTokenRecord {
  std::string id;
  std::string secret;
  std::string label;
  std::vector<std::string> executor_ids;
  std::int64_t created_ms = 0;
  bool all_executors = false;

  [[nodiscard]] bool allows(std::string_view executor_id) const noexcept;
  /// 4-character display tag, safe to render in the WebGUI.
  [[nodiscard]] std::string fingerprint() const;
};

/// In-memory MCP token store (the server is single-threaded, no persistence yet).
class McpTokenStore {
public:
  static constexpr std::size_t k_max_tokens = 64U;

  /// Creates a token for the given executors. `all_executors` binds it to every
  /// executor, present and future.
  [[nodiscard]] Result<McpTokenRecord> create(std::string label, std::vector<std::string> executor_ids,
                                              bool all_executors);

  /// Constant-time lookup by secret; nullptr when the token does not exist.
  [[nodiscard]] const McpTokenRecord* authenticate(std::string_view secret) const noexcept;

  [[nodiscard]] const McpTokenRecord* find(std::string_view id) const noexcept;

  [[nodiscard]] bool revoke(std::string_view id);

  [[nodiscard]] std::vector<McpTokenRecord> records() const;

  [[nodiscard]] std::size_t size() const noexcept;

private:
  std::vector<McpTokenRecord> tokens_;
};

/// Per-executor profile store keyed by executor id.
class ExecutorProfileStore {
public:
  void set(std::string executor_id, ExecutorProfile profile);

  [[nodiscard]] const ExecutorProfile* find(std::string_view executor_id) const noexcept;

  [[nodiscard]] std::vector<std::pair<std::string, ExecutorProfile>> entries() const;

  void remove(std::string_view executor_id);

private:
  std::vector<std::pair<std::string, ExecutorProfile>> entries_;
};

} // namespace mhpc
