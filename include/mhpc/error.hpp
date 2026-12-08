#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include <tl/expected.hpp>

namespace mhpc {

/// Stable error categories shared by every layer (MCP, RPC, Slurm, sandbox).
enum class ErrorOpcode : std::uint32_t {
  InvalidArgument = 1,
  Unauthorized = 2,
  PermissionDenied = 3,
  NotFound = 4,
  ProtocolError = 5,
  Disconnected = 6,
  Timeout = 7,
  IoFailure = 8,
  SlurmUnavailable = 9,
  SlurmCommandFailed = 10,
  SandboxViolation = 11,
  SubprocessFailed = 12,
  InternalError = 13,
};

/// Highest defined ErrorOpcode value; keeps wire/error mapping in sync.
inline constexpr std::uint32_t k_error_opcode_max = static_cast<std::uint32_t>(ErrorOpcode::InternalError);

/// A fallible operation's error: an opcode, an optional errno and a message.
struct MhpcError {
  ErrorOpcode opcode = ErrorOpcode::InternalError;
  std::int32_t sys_errno = 0;
  std::string message;
};

/// Result<T> is the mhpc spelling of tl::expected<T, MhpcError>. It derives from
/// tl::expected so it keeps the whole expected API, but it also converts
/// implicitly from an MhpcError: a fallible function can simply
/// `return make_error(...)` without wrapping it in tl::unexpected at every call
/// site.
template <typename T> class Result : public tl::expected<T, MhpcError> {
public:
  using Base = tl::expected<T, MhpcError>;
  using Base::Base;

  Result() = default;
  Result(const Base& other) : Base(other) {}
  Result(Base&& other) : Base(std::move(other)) {}

  // NOLINTNEXTLINE(google-explicit-constructor): deliberate error conversion.
  Result(MhpcError error) : Base(tl::unexpected<MhpcError>(std::move(error))) {}

  Result& operator=(const Base& other) {
    Base::operator=(other);
    return *this;
  }
  Result& operator=(Base&& other) {
    Base::operator=(std::move(other));
    return *this;
  }
  Result& operator=(tl::unexpected<MhpcError> unexpected) {
    Base::operator=(std::move(unexpected));
    return *this;
  }
};

/// Result<void> for operations that only succeed or fail.
using Status = Result<void>;

[[nodiscard]] std::string_view error_opcode_name(ErrorOpcode opcode) noexcept;

/// Human readable "opcode: message (errno)" rendering for logs.
[[nodiscard]] std::string error_to_string(const MhpcError& error);

[[nodiscard]] MhpcError make_error(ErrorOpcode opcode, std::string message);

[[nodiscard]] MhpcError make_errno_error(ErrorOpcode opcode, std::string message, std::int32_t sys_errno);

/// Builds an error from the current errno value.
[[nodiscard]] MhpcError make_last_os_error(ErrorOpcode opcode, std::string message);

/// Renders a numeric errno the same way strerror does, without exceptions.
[[nodiscard]] std::string errno_to_string(std::int32_t sys_errno);

} // namespace mhpc
