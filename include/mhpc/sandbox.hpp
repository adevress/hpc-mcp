#pragma once

#include <bitset>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mhpc/error.hpp>
#include <mhpc/json.hpp>

namespace mhpc {

/// How a host path is exposed inside the sandbox.
enum class MountMode : std::uint8_t {
  Deny = 0,
  ReadOnly = 1,
  ReadWrite = 2,
};

struct MountRule {
  std::string path;
  MountMode mode = MountMode::ReadOnly;
};

/// Bit positions of the sandbox policy flags (one std::bitset, no bool soup).
struct SandboxFlag {
  static constexpr std::uint64_t k_unshare_user = 0;
  static constexpr std::uint64_t k_unshare_pid = 1;
  static constexpr std::uint64_t k_unshare_ipc = 2;
  static constexpr std::uint64_t k_unshare_uts = 3;
  static constexpr std::uint64_t k_unshare_cgroup = 4;
  static constexpr std::uint64_t k_allow_network = 5;
  static constexpr std::uint64_t k_die_with_parent = 6;
  static constexpr std::uint64_t k_new_session = 7;
  static constexpr std::uint64_t k_clearenv = 8;
  static constexpr std::uint64_t k_mount_system_ro = 9;
  static constexpr std::uint64_t k_count = 10;
};

/// The operator-defined sandbox: the upper bound of every MCP/bwrap action.
struct SandboxPolicy {
  std::string working_dir;
  std::vector<MountRule> mounts;
  std::vector<std::string> env_allowlist;
  std::bitset<SandboxFlag::k_count> flags{};

  /// Safe default: everything unshared, network denied, workdir read-write.
  [[nodiscard]] static SandboxPolicy make_default(std::string working_dir);

  [[nodiscard]] bool flag(std::uint64_t index) const noexcept;
  void set_flag(std::uint64_t index, bool value) noexcept;
};

/// Result of validating a policy independently of the host filesystem.
[[nodiscard]] Status validate_policy(const SandboxPolicy& policy);

/// Filesystem confinement: resolves a requested path and checks it against the
/// policy mounts with longest-prefix matching. Symlink/traversal resistant.
class PathJail {
public:
  PathJail() = default;
  explicit PathJail(SandboxPolicy policy);

  /// Builds a jail, canonicalizing the policy mounts and working directory.
  [[nodiscard]] static Result<PathJail> create(SandboxPolicy policy);

  /// Canonicalizes a path for reading and checks it is readable.
  [[nodiscard]] Result<std::string> validate_read(std::string_view path) const;

  /// Canonicalizes a path for writing/creating and checks it is writable.
  [[nodiscard]] Result<std::string> validate_write(std::string_view path) const;

  [[nodiscard]] const SandboxPolicy& policy() const noexcept;

private:
  [[nodiscard]] Result<std::string> resolve(std::string_view path) const;
  [[nodiscard]] Result<MountMode> match_mount(std::string_view canonical) const;

  SandboxPolicy policy_{};
  std::vector<MountRule> canonical_mounts_{};
};

/// Builds the exact bubblewrap argv for a policy and a command.
[[nodiscard]] Result<std::vector<std::string>> build_bwrap_argv(const SandboxPolicy& policy, std::string_view bwrap_bin,
                                                                std::span<const std::string> command);

/// Single-quotes one argument for a /bin/sh wrapper script.
[[nodiscard]] std::string shell_quote(std::string_view value);

/// RPC/MCP JSON representation of a policy.
[[nodiscard]] Json sandbox_policy_to_json(const SandboxPolicy& policy);
/// Parses a policy from its JSON representation, overriding only the fields
/// present in `value` and keeping `base` for the others.
[[nodiscard]] Result<SandboxPolicy> sandbox_policy_from_json(const Json& value, const SandboxPolicy& base);

} // namespace mhpc
