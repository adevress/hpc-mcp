#include <mhpc/error.hpp>

#include <cerrno>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace mhpc {

std::string_view error_opcode_name(ErrorOpcode opcode) noexcept {
  switch (opcode) {
  case ErrorOpcode::InvalidArgument:
    return "invalid_argument";
  case ErrorOpcode::Unauthorized:
    return "unauthorized";
  case ErrorOpcode::PermissionDenied:
    return "permission_denied";
  case ErrorOpcode::NotFound:
    return "not_found";
  case ErrorOpcode::ProtocolError:
    return "protocol_error";
  case ErrorOpcode::Disconnected:
    return "disconnected";
  case ErrorOpcode::Timeout:
    return "timeout";
  case ErrorOpcode::IoFailure:
    return "io_failure";
  case ErrorOpcode::SlurmUnavailable:
    return "slurm_unavailable";
  case ErrorOpcode::SlurmCommandFailed:
    return "slurm_command_failed";
  case ErrorOpcode::SandboxViolation:
    return "sandbox_violation";
  case ErrorOpcode::SubprocessFailed:
    return "subprocess_failed";
  case ErrorOpcode::InternalError:
    return "internal_error";
  }
  return "unknown";
}

std::string errno_to_string(std::int32_t sys_errno) {
  if (sys_errno == 0) {
    return {};
  }
  // strerror is intentionally used at this POSIX boundary.
  const char* text = std::strerror(sys_errno);
  if (text == nullptr) {
    return "errno";
  }
  return std::string{text};
}

std::string error_to_string(const MhpcError& error) {
  std::string out{error_opcode_name(error.opcode)};
  out += ": ";
  out += error.message;
  if (error.sys_errno != 0) {
    out += " (";
    out += errno_to_string(error.sys_errno);
    out += ")";
  }
  return out;
}

MhpcError make_error(ErrorOpcode opcode, std::string message) {
  MhpcError error{};
  error.opcode = opcode;
  error.message = std::move(message);
  return error;
}

MhpcError make_errno_error(ErrorOpcode opcode, std::string message, std::int32_t sys_errno) {
  MhpcError error{};
  error.opcode = opcode;
  error.sys_errno = sys_errno;
  error.message = std::move(message);
  return error;
}

MhpcError make_last_os_error(ErrorOpcode opcode, std::string message) {
  return make_errno_error(opcode, std::move(message), errno);
}

} // namespace mhpc
