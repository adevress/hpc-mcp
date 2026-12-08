#include <mhpc/sandbox.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhpc {

namespace {

[[nodiscard]] bool has_control_characters(std::string_view value) {
  for (const char raw : value) {
    const auto byte = static_cast<unsigned char>(raw);
    if (byte < 0x20U || byte == 0x7FU) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool is_absolute(std::string_view path) { return !path.empty() && path.front() == '/'; }

[[nodiscard]] std::vector<std::string> split_components(std::string_view path) {
  std::vector<std::string> parts;
  std::string current;
  for (const char raw : path) {
    if (raw == '/') {
      if (!current.empty()) {
        parts.push_back(std::move(current));
        current.clear();
      }
    } else {
      current.push_back(raw);
    }
  }
  if (!current.empty()) {
    parts.push_back(std::move(current));
  }
  return parts;
}

/// True when `canonical` is `prefix` or a child of it.
[[nodiscard]] bool path_within(std::string_view canonical, std::string_view prefix) {
  if (prefix == "/") {
    return true;
  }
  if (canonical == prefix) {
    return true;
  }
  return canonical.size() > prefix.size() && canonical.compare(0, prefix.size(), prefix) == 0 &&
         canonical[prefix.size()] == '/';
}

/// Resolves a path against the real filesystem. When `require_existing` is set
/// the whole path must exist; otherwise the deepest existing ancestor is
/// resolved and the remaining components must be plain names.
[[nodiscard]] Result<std::string> canonicalize(std::string_view raw, bool require_existing) {
  const std::vector<std::string> parts = split_components(raw);
  std::string existing = "/";
  std::size_t consumed = 0;
  for (; consumed < parts.size(); consumed += 1) {
    std::string candidate = existing;
    if (candidate.back() != '/') {
      candidate.push_back('/');
    }
    candidate += parts[consumed];
    char* resolved = ::realpath(candidate.c_str(), nullptr);
    if (resolved == nullptr) {
      break;
    }
    existing.assign(resolved);
    ::free(resolved);
  }

  if (require_existing && consumed < parts.size()) {
    return make_errno_error(ErrorOpcode::NotFound, "path does not exist", ENOENT);
  }

  std::string result = existing;
  for (; consumed < parts.size(); consumed += 1) {
    const std::string& component = parts[consumed];
    if (component.empty() || component == "." || component == "..") {
      return make_error(ErrorOpcode::InvalidArgument, "path contains a non-canonical component");
    }
    if (result.back() != '/') {
      result.push_back('/');
    }
    result += component;
  }
  if (result.empty()) {
    result = "/";
  }
  return result;
}

} // namespace

SandboxPolicy SandboxPolicy::make_default(std::string working_dir) {
  SandboxPolicy policy{};
  policy.working_dir = std::move(working_dir);
  policy.set_flag(SandboxFlag::k_unshare_user, true);
  policy.set_flag(SandboxFlag::k_unshare_pid, true);
  policy.set_flag(SandboxFlag::k_unshare_ipc, true);
  policy.set_flag(SandboxFlag::k_unshare_uts, true);
  policy.set_flag(SandboxFlag::k_unshare_cgroup, true);
  policy.set_flag(SandboxFlag::k_die_with_parent, true);
  policy.set_flag(SandboxFlag::k_new_session, true);
  policy.set_flag(SandboxFlag::k_clearenv, true);
  policy.set_flag(SandboxFlag::k_mount_system_ro, true);
  policy.set_flag(SandboxFlag::k_allow_network, false);
  if (!policy.working_dir.empty()) {
    policy.mounts.push_back(MountRule{policy.working_dir, MountMode::ReadWrite});
  }
  return policy;
}

bool SandboxPolicy::flag(std::uint64_t index) const noexcept { return flags.test(static_cast<std::size_t>(index)); }

void SandboxPolicy::set_flag(std::uint64_t index, bool value) noexcept {
  flags.set(static_cast<std::size_t>(index), value);
}

Status validate_policy(const SandboxPolicy& policy) {
  if (!policy.working_dir.empty()) {
    if (!is_absolute(policy.working_dir)) {
      return make_error(ErrorOpcode::InvalidArgument, "sandbox working_dir must be absolute");
    }
    if (has_control_characters(policy.working_dir)) {
      return make_error(ErrorOpcode::InvalidArgument, "sandbox working_dir contains control characters");
    }
  }
  for (const MountRule& rule : policy.mounts) {
    if (rule.path.empty() || !is_absolute(rule.path)) {
      return make_error(ErrorOpcode::InvalidArgument, "sandbox mount path must be absolute");
    }
    if (has_control_characters(rule.path)) {
      return make_error(ErrorOpcode::InvalidArgument, "sandbox mount path contains control characters");
    }
    if (rule.path == "/" && rule.mode == MountMode::ReadWrite) {
      return make_error(ErrorOpcode::PermissionDenied, "refusing to expose / read-write");
    }
  }
  for (const std::string& key : policy.env_allowlist) {
    if (key.empty() || key.find('=') != std::string::npos || has_control_characters(key)) {
      return make_error(ErrorOpcode::InvalidArgument, "invalid environment allowlist entry");
    }
  }
  return {};
}

PathJail::PathJail(SandboxPolicy policy) : policy_(std::move(policy)), canonical_mounts_(policy_.mounts) {}

Result<PathJail> PathJail::create(SandboxPolicy policy) {
  Status valid = validate_policy(policy);
  if (!valid) {
    return valid.error();
  }
  std::vector<MountRule> canonical_mounts;
  canonical_mounts.reserve(policy.mounts.size());
  for (const MountRule& rule : policy.mounts) {
    Result<std::string> canonical = canonicalize(rule.path, true);
    if (!canonical) {
      return make_error(ErrorOpcode::InvalidArgument, "sandbox mount does not exist: " + rule.path);
    }
    canonical_mounts.push_back(MountRule{std::move(*canonical), rule.mode});
  }
  if (!policy.working_dir.empty()) {
    Result<std::string> canonical = canonicalize(policy.working_dir, true);
    if (!canonical) {
      return make_error(ErrorOpcode::InvalidArgument, "sandbox working_dir does not exist: " + policy.working_dir);
    }
    policy.working_dir = std::move(*canonical);
  }
  PathJail jail;
  jail.policy_ = std::move(policy);
  jail.canonical_mounts_ = std::move(canonical_mounts);
  return jail;
}

Result<std::string> PathJail::resolve(std::string_view path) const {
  if (path.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "empty path");
  }
  if (has_control_characters(path)) {
    return make_error(ErrorOpcode::InvalidArgument, "path contains control characters");
  }
  std::string absolute{path};
  if (!is_absolute(absolute)) {
    if (policy_.working_dir.empty()) {
      return make_error(ErrorOpcode::InvalidArgument, "relative path without a sandbox working_dir");
    }
    absolute = policy_.working_dir + "/" + absolute;
  }
  return canonicalize(absolute, false);
}

Result<MountMode> PathJail::match_mount(std::string_view canonical) const {
  MountMode best_mode = MountMode::Deny;
  std::size_t best_length = 0;
  bool found = false;
  for (const MountRule& rule : canonical_mounts_) {
    if (!path_within(canonical, rule.path)) {
      continue;
    }
    if (!found || rule.path.size() > best_length) {
      best_mode = rule.mode;
      best_length = rule.path.size();
      found = true;
    }
  }
  if (!found) {
    return make_error(ErrorOpcode::PermissionDenied, "path is outside the sandbox");
  }
  return best_mode;
}

Result<std::string> PathJail::validate_read(std::string_view path) const {
  Result<std::string> resolved = resolve(path);
  if (!resolved) {
    return resolved.error();
  }
  // A read must target an existing entry.
  Result<std::string> existing = canonicalize(*resolved, true);
  if (!existing) {
    return make_error(ErrorOpcode::NotFound, "path does not exist: " + *resolved);
  }
  Result<MountMode> mode = match_mount(*existing);
  if (!mode) {
    return mode.error();
  }
  if (*mode == MountMode::Deny) {
    return make_error(ErrorOpcode::PermissionDenied, "path is denied by the sandbox");
  }
  return existing;
}

Result<std::string> PathJail::validate_write(std::string_view path) const {
  Result<std::string> resolved = resolve(path);
  if (!resolved) {
    return resolved.error();
  }
  Result<MountMode> mode = match_mount(*resolved);
  if (!mode) {
    return mode.error();
  }
  if (*mode != MountMode::ReadWrite) {
    return make_error(ErrorOpcode::PermissionDenied, "path is not writable in the sandbox");
  }
  return resolved;
}

const SandboxPolicy& PathJail::policy() const noexcept { return policy_; }

Json sandbox_policy_to_json(const SandboxPolicy& policy) {
  Json out = Json::object();
  out.set("working_dir", Json::string(policy.working_dir));
  Json mounts = Json::array();
  for (const MountRule& mount : policy.mounts) {
    Json entry = Json::object();
    entry.set("path", Json::string(mount.path));
    const char* mode = mount.mode == MountMode::ReadWrite ? "rw" : (mount.mode == MountMode::Deny ? "deny" : "ro");
    entry.set("mode", Json::string(mode));
    mounts.push_back(std::move(entry));
  }
  out.set("mounts", std::move(mounts));
  out.set("allow_network", Json::boolean(policy.flag(SandboxFlag::k_allow_network)));
  Json unshare = Json::array();
  for (const auto& [index, name] : {std::pair<std::uint64_t, const char*>{SandboxFlag::k_unshare_user, "user"},
                                    {SandboxFlag::k_unshare_pid, "pid"},
                                    {SandboxFlag::k_unshare_ipc, "ipc"},
                                    {SandboxFlag::k_unshare_uts, "uts"},
                                    {SandboxFlag::k_unshare_cgroup, "cgroup"}}) {
    if (policy.flag(index)) {
      unshare.push_back(Json::string(name));
    }
  }
  out.set("unshare", std::move(unshare));
  out.set("mount_system_ro", Json::boolean(policy.flag(SandboxFlag::k_mount_system_ro)));
  Json env = Json::array();
  for (const std::string& key : policy.env_allowlist) {
    env.push_back(Json::string(key));
  }
  out.set("env_allowlist", std::move(env));
  return out;
}

Result<SandboxPolicy> sandbox_policy_from_json(const Json& value, const SandboxPolicy& base) {
  if (!value.is_object()) {
    return make_error(ErrorOpcode::InvalidArgument, "sandbox policy must be an object");
  }
  SandboxPolicy policy = base;
  const bool has_working_dir = value.find("working_dir") != nullptr;
  const bool has_mounts = value.find("mounts") != nullptr;
  if (has_working_dir) {
    policy.working_dir = std::string{value.string_at("working_dir").value_or("")};
  }
  if (const Json* mounts = value.find("mounts"); mounts != nullptr && mounts->is_array()) {
    policy.mounts.clear();
    for (const Json& entry : mounts->array_items()) {
      MountRule rule{};
      rule.path = std::string{entry.string_at("path").value_or("")};
      const std::string mode{entry.string_at("mode").value_or("ro")};
      if (mode == "rw") {
        rule.mode = MountMode::ReadWrite;
      } else if (mode == "deny") {
        rule.mode = MountMode::Deny;
      } else {
        rule.mode = MountMode::ReadOnly;
      }
      policy.mounts.push_back(std::move(rule));
    }
  } else if (has_working_dir) {
    // A bare working_dir update (the WebGUI form) must not leave the jail with
    // no mount at all: expose the new directory read-write by default.
    policy.mounts.clear();
    if (!policy.working_dir.empty()) {
      policy.mounts.push_back(MountRule{policy.working_dir, MountMode::ReadWrite});
    }
  }
  if (value.find("allow_network") != nullptr) {
    policy.set_flag(SandboxFlag::k_allow_network, value.bool_at("allow_network").value_or(false));
  }
  if (value.find("mount_system_ro") != nullptr) {
    policy.set_flag(SandboxFlag::k_mount_system_ro, value.bool_at("mount_system_ro").value_or(true));
  }
  policy.set_flag(SandboxFlag::k_die_with_parent, true);
  policy.set_flag(SandboxFlag::k_new_session, true);
  policy.set_flag(SandboxFlag::k_clearenv, true);
  struct UnshareFlag {
    std::uint64_t index;
    const char* name;
  };
  const std::array<UnshareFlag, 5> unshare_flags{{
      {SandboxFlag::k_unshare_user, "user"},
      {SandboxFlag::k_unshare_pid, "pid"},
      {SandboxFlag::k_unshare_ipc, "ipc"},
      {SandboxFlag::k_unshare_uts, "uts"},
      {SandboxFlag::k_unshare_cgroup, "cgroup"},
  }};
  if (const Json* unshare = value.find("unshare"); unshare != nullptr && unshare->is_array()) {
    for (const UnshareFlag& flag : unshare_flags) {
      bool enabled = false;
      for (const Json& item : unshare->array_items()) {
        if (item.as_string().value_or("") == flag.name) {
          enabled = true;
        }
      }
      policy.set_flag(flag.index, enabled);
    }
  }
  if (const Json* env = value.find("env_allowlist"); env != nullptr && env->is_array()) {
    policy.env_allowlist.clear();
    for (const Json& item : env->array_items()) {
      policy.env_allowlist.push_back(std::string{item.as_string().value_or("")});
    }
  }
  return policy;
}

std::string shell_quote(std::string_view value) {
  std::string out;
  out.reserve(value.size() + 2U);
  out.push_back('\'');
  for (const char raw : value) {
    if (raw == '\'') {
      out += "'\\''";
    } else {
      out.push_back(raw);
    }
  }
  out.push_back('\'');
  return out;
}

Result<std::vector<std::string>> build_bwrap_argv(const SandboxPolicy& policy, std::string_view bwrap_bin,
                                                  std::span<const std::string> command) {
  if (command.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "sandbox command is empty");
  }
  Status valid = validate_policy(policy);
  if (!valid) {
    return valid.error();
  }

  std::vector<std::string> argv;
  argv.push_back(bwrap_bin.empty() ? "bwrap" : std::string{bwrap_bin});

  if (policy.flag(SandboxFlag::k_die_with_parent)) {
    argv.emplace_back("--die-with-parent");
  }
  if (policy.flag(SandboxFlag::k_new_session)) {
    argv.emplace_back("--new-session");
  }
  if (policy.flag(SandboxFlag::k_unshare_user)) {
    argv.emplace_back("--unshare-user");
  }
  if (policy.flag(SandboxFlag::k_unshare_pid)) {
    argv.emplace_back("--unshare-pid");
  }
  if (policy.flag(SandboxFlag::k_unshare_ipc)) {
    argv.emplace_back("--unshare-ipc");
  }
  if (policy.flag(SandboxFlag::k_unshare_uts)) {
    argv.emplace_back("--unshare-uts");
  }
  if (policy.flag(SandboxFlag::k_unshare_cgroup)) {
    argv.emplace_back("--unshare-cgroup-try");
  }
  argv.emplace_back(policy.flag(SandboxFlag::k_allow_network) ? "--share-net" : "--unshare-net");

  if (policy.flag(SandboxFlag::k_clearenv)) {
    argv.emplace_back("--clearenv");
    argv.emplace_back("--setenv");
    argv.emplace_back("PATH");
    argv.emplace_back("/usr/bin:/bin");
    if (!policy.working_dir.empty()) {
      argv.emplace_back("--setenv");
      argv.emplace_back("HOME");
      argv.emplace_back(policy.working_dir);
    }
    for (const std::string& key : policy.env_allowlist) {
      const char* value = std::getenv(key.c_str());
      if (value != nullptr) {
        argv.emplace_back("--setenv");
        argv.emplace_back(key);
        argv.emplace_back(value);
      }
    }
  }

  if (policy.flag(SandboxFlag::k_mount_system_ro)) {
    argv.emplace_back("--ro-bind");
    argv.emplace_back("/usr");
    argv.emplace_back("/usr");
    for (const std::string_view root : {"/bin", "/sbin", "/lib", "/lib64", "/etc/alternatives", "/nix"}) {
      argv.emplace_back("--ro-bind-try");
      argv.emplace_back(root);
      argv.emplace_back(root);
    }
    argv.emplace_back("--proc");
    argv.emplace_back("/proc");
    argv.emplace_back("--dev");
    argv.emplace_back("/dev");
    argv.emplace_back("--tmpfs");
    argv.emplace_back("/tmp");
  }

  std::vector<MountRule> sorted = policy.mounts;
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const MountRule& lhs, const MountRule& rhs) { return lhs.path.size() < rhs.path.size(); });
  for (const MountRule& rule : sorted) {
    switch (rule.mode) {
    case MountMode::ReadOnly:
      argv.emplace_back("--ro-bind");
      argv.emplace_back(rule.path);
      argv.emplace_back(rule.path);
      break;
    case MountMode::ReadWrite:
      argv.emplace_back("--bind");
      argv.emplace_back(rule.path);
      argv.emplace_back(rule.path);
      break;
    case MountMode::Deny:
      argv.emplace_back("--tmpfs");
      argv.emplace_back(rule.path);
      break;
    }
  }

  if (!policy.working_dir.empty()) {
    argv.emplace_back("--chdir");
    argv.emplace_back(policy.working_dir);
  }

  argv.emplace_back("--");
  for (const std::string& element : command) {
    argv.push_back(element);
  }
  return argv;
}

} // namespace mhpc
