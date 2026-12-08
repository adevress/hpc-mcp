#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include <fmt/format.h>

namespace mhpc {

enum class LogLevel : std::uint8_t {
  Debug = 0,
  Info = 1,
  Warn = 2,
  Error = 3,
};

/// Sets the global minimum level written to stderr.
void log_set_level(LogLevel level);

[[nodiscard]] LogLevel log_level() noexcept;

[[nodiscard]] bool log_enabled(LogLevel level) noexcept;

/// Formats and writes one line to stderr; secrets must never be passed here.
void log_write(LogLevel level, std::string message);

template <typename... Args> void log_debug(fmt::format_string<Args...> format, Args&&... args) {
  if (log_enabled(LogLevel::Debug)) {
    log_write(LogLevel::Debug, fmt::format(format, std::forward<Args>(args)...));
  }
}

template <typename... Args> void log_info(fmt::format_string<Args...> format, Args&&... args) {
  if (log_enabled(LogLevel::Info)) {
    log_write(LogLevel::Info, fmt::format(format, std::forward<Args>(args)...));
  }
}

template <typename... Args> void log_warn(fmt::format_string<Args...> format, Args&&... args) {
  if (log_enabled(LogLevel::Warn)) {
    log_write(LogLevel::Warn, fmt::format(format, std::forward<Args>(args)...));
  }
}

template <typename... Args> void log_error(fmt::format_string<Args...> format, Args&&... args) {
  if (log_enabled(LogLevel::Error)) {
    log_write(LogLevel::Error, fmt::format(format, std::forward<Args>(args)...));
  }
}

} // namespace mhpc
