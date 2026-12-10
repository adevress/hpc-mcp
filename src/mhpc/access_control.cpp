#include <mhpc/access_control.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mhpc/crypto_token.hpp>
#include <mhpc/mcp_protocol.hpp>

namespace mhpc {

namespace {

[[nodiscard]] bool is_space(char raw) noexcept { return raw == ' ' || raw == '\t' || raw == '\r' || raw == '\n'; }

[[nodiscard]] bool is_control(char raw) noexcept {
  const auto byte = static_cast<unsigned char>(raw);
  return byte < 0x20U || byte == 0x7FU;
}

[[nodiscard]] std::string_view trim_view(std::string_view value) noexcept {
  while (!value.empty() && is_space(value.front())) {
    value.remove_prefix(1U);
  }
  while (!value.empty() && is_space(value.back())) {
    value.remove_suffix(1U);
  }
  return value;
}

/// Reads an optional string field, defaulting to the base value when absent.
[[nodiscard]] std::string string_or(const Json& value, std::string_view key, const std::string& fallback) {
  const std::optional<std::string_view> found = value.string_at(key);
  if (!found.has_value()) {
    return fallback;
  }
  return std::string{*found};
}

[[nodiscard]] Result<std::vector<std::string>> prefixes_from_json(const Json& value,
                                                                  const std::vector<std::string>& base) {
  const Json* field = value.find("workdir_prefixes");
  if (field == nullptr || !field->is_array()) {
    return base;
  }
  std::vector<std::string> prefixes;
  for (const Json& item : field->array_items()) {
    const std::optional<std::string_view> text = item.as_string();
    if (!text.has_value()) {
      return make_error(ErrorOpcode::InvalidArgument, "workdir_prefixes must contain strings");
    }
    Result<std::string> normalized = normalize_workdir_prefix(*text);
    if (!normalized) {
      return normalized.error();
    }
    prefixes.push_back(std::move(*normalized));
  }
  return prefixes;
}

} // namespace

Json profile_to_json(const ExecutorProfile& profile) {
  Json out = Json::object();
  out.set("name", Json::string(profile.name));
  out.set("description", Json::string(profile.description));
  out.set("partition", Json::string(profile.partition));
  out.set("account", Json::string(profile.account));
  out.set("qos", Json::string(profile.qos));
  Json prefixes = Json::array();
  for (const std::string& prefix : profile.workdir_prefixes) {
    prefixes.push_back(Json::string(prefix));
  }
  out.set("workdir_prefixes", std::move(prefixes));
  return out;
}

Result<ExecutorProfile> profile_from_json(const Json& value, const ExecutorProfile& base) {
  if (!value.is_object()) {
    return make_error(ErrorOpcode::InvalidArgument, "profile must be a JSON object");
  }
  ExecutorProfile profile{};
  profile.name = string_or(value, "name", base.name);
  profile.description = string_or(value, "description", base.description);
  profile.partition = string_or(value, "partition", base.partition);
  profile.account = string_or(value, "account", base.account);
  profile.qos = string_or(value, "qos", base.qos);
  Result<std::vector<std::string>> prefixes = prefixes_from_json(value, base.workdir_prefixes);
  if (!prefixes) {
    return prefixes.error();
  }
  profile.workdir_prefixes = std::move(*prefixes);
  return profile;
}

Result<std::vector<std::string>> split_workdir_prefixes(std::string_view text) {
  std::vector<std::string> prefixes;
  std::size_t start = 0;
  while (start <= text.size()) {
    std::size_t end = text.find_first_of(",\n", start);
    if (end == std::string_view::npos) {
      end = text.size();
    }
    const std::string_view token = trim_view(text.substr(start, end - start));
    if (!token.empty()) {
      Result<std::string> normalized = normalize_workdir_prefix(token);
      if (!normalized) {
        return normalized.error();
      }
      prefixes.push_back(std::move(*normalized));
    }
    if (end >= text.size()) {
      break;
    }
    start = end + 1U;
  }
  return prefixes;
}

Result<std::string> normalize_workdir_prefix(std::string_view prefix) {
  const std::string_view trimmed = trim_view(prefix);
  if (trimmed.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "workdir prefix is empty");
  }
  if (trimmed.front() != '/') {
    return make_error(ErrorOpcode::InvalidArgument, "workdir prefix must be an absolute path");
  }
  if (trimmed.size() > 512U) {
    return make_error(ErrorOpcode::InvalidArgument, "workdir prefix is too long");
  }
  std::string normalized;
  normalized.reserve(trimmed.size());
  std::size_t start = 0;
  while (start < trimmed.size()) {
    while (start < trimmed.size() && trimmed[start] == '/') {
      start += 1U;
    }
    std::size_t end = trimmed.find('/', start);
    if (end == std::string_view::npos) {
      end = trimmed.size();
    }
    const std::string_view segment = trimmed.substr(start, end - start);
    start = end;
    if (segment.empty() || segment == ".") {
      continue;
    }
    if (segment == "..") {
      return make_error(ErrorOpcode::InvalidArgument, "workdir prefix must not contain '..'");
    }
    for (const char raw : segment) {
      if (is_control(raw)) {
        return make_error(ErrorOpcode::InvalidArgument, "workdir prefix contains control characters");
      }
    }
    normalized.push_back('/');
    normalized.append(segment);
  }
  if (normalized.empty()) {
    normalized = "/";
  }
  return normalized;
}

bool path_has_prefix(std::string_view path, std::string_view prefix) noexcept {
  if (path.empty() || prefix.empty()) {
    return false;
  }
  if (prefix == "/") {
    return path.front() == '/';
  }
  if (path.size() < prefix.size()) {
    return false;
  }
  if (path.compare(0U, prefix.size(), prefix) != 0) {
    return false;
  }
  return path.size() == prefix.size() || path[prefix.size()] == '/';
}

Status check_workdir_prefixes(const std::vector<std::string>& prefixes, std::string_view path) {
  if (prefixes.empty() || path.empty()) {
    return {};
  }
  Result<std::string> normalized = normalize_workdir_prefix(path);
  if (!normalized) {
    return make_error(ErrorOpcode::PermissionDenied,
                      "path must be an absolute path inside the executor workdir prefixes");
  }
  for (const std::string& prefix : prefixes) {
    if (path_has_prefix(*normalized, prefix)) {
      return {};
    }
  }
  std::string message{"path '"};
  message += std::string{path};
  message += "' is outside the executor workdir prefixes";
  return make_error(ErrorOpcode::PermissionDenied, std::move(message));
}

Status apply_profile_to_tool_call(std::string_view tool, const ExecutorProfile& profile, Json& params) {
  if (!params.is_object()) {
    return {};
  }
  if (tool == "slurm_submit_job") {
    if (!profile.partition.empty() && params.string_at("partition").value_or("").empty()) {
      params.set("partition", Json::string(profile.partition));
    }
    if (!profile.account.empty() && params.string_at("account").value_or("").empty()) {
      params.set("account", Json::string(profile.account));
    }
    if (!profile.qos.empty() && params.string_at("qos").value_or("").empty()) {
      params.set("qos", Json::string(profile.qos));
    }
    if (params.string_at("working_dir").value_or("").empty() && !profile.workdir_prefixes.empty()) {
      params.set("working_dir", Json::string(profile.workdir_prefixes.front()));
    }
    // Only the working directory anchors the submission inside the profile; the
    // output/error paths stay relative to it and remain subject to the sandbox.
    return check_workdir_prefixes(profile.workdir_prefixes, params.string_at("working_dir").value_or(""));
  }
  if (tool == "sandbox_fs_list" || tool == "sandbox_fs_read" || tool == "sandbox_fs_write") {
    return check_workdir_prefixes(profile.workdir_prefixes, params.string_at("path").value_or(""));
  }
  return {};
}

bool McpTokenRecord::allows(std::string_view executor_id) const noexcept {
  if (all_executors) {
    return true;
  }
  for (const std::string& allowed : executor_ids) {
    if (allowed == executor_id) {
      return true;
    }
  }
  return false;
}

std::string McpTokenRecord::fingerprint() const {
  if (secret.size() <= 8U) {
    return secret;
  }
  return secret.substr(secret.size() - 8U);
}

Result<McpTokenRecord> McpTokenStore::create(std::string label, std::vector<std::string> executor_ids,
                                             bool all_executors) {
  if (tokens_.size() >= k_max_tokens) {
    return make_error(ErrorOpcode::InvalidArgument, "too many MCP tokens");
  }
  if (!all_executors && executor_ids.empty()) {
    return make_error(ErrorOpcode::InvalidArgument,
                      "select at least one executor, or create a token for all executors");
  }
  Result<std::string> id = generate_token(8U);
  if (!id) {
    return id.error();
  }
  Result<std::string> secret = generate_token(32U);
  if (!secret) {
    return secret.error();
  }
  McpTokenRecord record{};
  record.id = std::move(*id);
  record.secret = std::move(*secret);
  record.label = label.empty() ? std::string{"mcp"} : std::move(label);
  record.executor_ids = std::move(executor_ids);
  record.created_ms = now_ms();
  record.all_executors = all_executors;
  tokens_.push_back(record);
  return record;
}

const McpTokenRecord* McpTokenStore::authenticate(std::string_view secret) const noexcept {
  if (secret.empty()) {
    return nullptr;
  }
  for (const McpTokenRecord& record : tokens_) {
    if (token_equals(record.secret, secret)) {
      return &record;
    }
  }
  return nullptr;
}

const McpTokenRecord* McpTokenStore::find(std::string_view id) const noexcept {
  for (const McpTokenRecord& record : tokens_) {
    if (record.id == id) {
      return &record;
    }
  }
  return nullptr;
}

bool McpTokenStore::revoke(std::string_view id) {
  for (auto iterator = tokens_.begin(); iterator != tokens_.end(); iterator += 1) {
    if (iterator->id == id) {
      tokens_.erase(iterator);
      return true;
    }
  }
  return false;
}

std::vector<McpTokenRecord> McpTokenStore::records() const { return tokens_; }

std::size_t McpTokenStore::size() const noexcept { return tokens_.size(); }

void ExecutorProfileStore::set(std::string executor_id, ExecutorProfile profile) {
  for (auto& entry : entries_) {
    if (entry.first == executor_id) {
      entry.second = std::move(profile);
      return;
    }
  }
  entries_.emplace_back(std::move(executor_id), std::move(profile));
}

const ExecutorProfile* ExecutorProfileStore::find(std::string_view executor_id) const noexcept {
  for (const auto& entry : entries_) {
    if (entry.first == executor_id) {
      return &entry.second;
    }
  }
  return nullptr;
}

std::vector<std::pair<std::string, ExecutorProfile>> ExecutorProfileStore::entries() const { return entries_; }

void ExecutorProfileStore::remove(std::string_view executor_id) {
  for (auto iterator = entries_.begin(); iterator != entries_.end(); iterator += 1) {
    if (iterator->first == executor_id) {
      entries_.erase(iterator);
      return;
    }
  }
}

} // namespace mhpc