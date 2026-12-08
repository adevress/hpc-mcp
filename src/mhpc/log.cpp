#include <mhpc/log.hpp>

#include <cstdio>
#include <string>
#include <string_view>

namespace mhpc {

namespace {
LogLevel g_level = LogLevel::Info;

constexpr std::string_view level_tag(LogLevel level) noexcept {
  switch (level) {
  case LogLevel::Debug:
    return "DEBUG";
  case LogLevel::Info:
    return "INFO";
  case LogLevel::Warn:
    return "WARN";
  case LogLevel::Error:
    return "ERROR";
  }
  return "INFO";
}
} // namespace

void log_set_level(LogLevel level) { g_level = level; }

LogLevel log_level() noexcept { return g_level; }

bool log_enabled(LogLevel level) noexcept {
  return static_cast<std::uint8_t>(level) >= static_cast<std::uint8_t>(g_level);
}

void log_write(LogLevel level, std::string message) {
  // stderr only, no <iostream>: secrets are never passed here.
  fmt::print(stderr, "[mhpc][{}] {}\n", level_tag(level), message);
}

} // namespace mhpc
