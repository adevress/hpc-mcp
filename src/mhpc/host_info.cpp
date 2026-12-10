#include <mhpc/host_info.hpp>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/utsname.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace mhpc {

namespace {

constexpr std::uint64_t k_max_text_file_bytes = 1024U * 1024U;

[[nodiscard]] bool is_space(char raw) noexcept { return raw == ' ' || raw == '\t' || raw == '\r' || raw == '\n'; }

[[nodiscard]] std::string_view trim_view(std::string_view value) noexcept {
  while (!value.empty() && is_space(value.front())) {
    value.remove_prefix(1U);
  }
  while (!value.empty() && is_space(value.back())) {
    value.remove_suffix(1U);
  }
  return value;
}

[[nodiscard]] std::vector<std::string_view> split_lines(std::string_view text) {
  std::vector<std::string_view> lines;
  std::size_t start = 0;
  while (start <= text.size()) {
    std::size_t end = text.find('\n', start);
    if (end == std::string_view::npos) {
      end = text.size();
    }
    lines.push_back(text.substr(start, end - start));
    if (end >= text.size()) {
      break;
    }
    start = end + 1U;
  }
  return lines;
}

/// Parses "12.34" into milli-units without locale/exception dependencies.
[[nodiscard]] Result<std::int64_t> parse_milli(std::string_view value) {
  const std::string_view trimmed = trim_view(value);
  if (trimmed.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "empty number");
  }
  std::int64_t whole = 0;
  std::int64_t fraction = 0;
  std::int64_t scale = 1;
  std::size_t index = 0;
  while (index < trimmed.size() && trimmed[index] >= '0' && trimmed[index] <= '9') {
    whole = whole * 10 + static_cast<std::int64_t>(trimmed[index] - '0');
    index += 1U;
  }
  if (index < trimmed.size() && trimmed[index] == '.') {
    index += 1U;
    while (index < trimmed.size() && trimmed[index] >= '0' && trimmed[index] <= '9') {
      if (scale < 1000) {
        fraction = fraction * 10 + static_cast<std::int64_t>(trimmed[index] - '0');
        scale *= 10;
      }
      index += 1U;
    }
  }
  if (index != trimmed.size()) {
    return make_error(ErrorOpcode::InvalidArgument, "invalid number");
  }
  while (scale < 1000) {
    fraction *= 10;
    scale *= 10;
  }
  return whole * 1000 + fraction;
}

[[nodiscard]] double milli_to_double(std::int64_t milli) noexcept { return static_cast<double>(milli) / 1000.0; }

/// Reads a KiB value from a /proc/meminfo style "Key:   123 kB" line.
[[nodiscard]] std::uint64_t meminfo_value(std::string_view text, std::string_view key) noexcept {
  for (const std::string_view line : split_lines(text)) {
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
      continue;
    }
    if (trim_view(line.substr(0, colon)) != key) {
      continue;
    }
    std::string_view value = trim_view(line.substr(colon + 1U));
    std::uint64_t number = 0;
    std::size_t index = 0;
    while (index < value.size() && value[index] >= '0' && value[index] <= '9') {
      number = number * 10U + static_cast<std::uint64_t>(value[index] - '0');
      index += 1U;
    }
    return number;
  }
  return 0;
}

[[nodiscard]] std::string parse_os_release(std::string_view text) {
  for (const std::string_view line : split_lines(text)) {
    if (line.rfind("PRETTY_NAME=", 0U) != 0U) {
      continue;
    }
    std::string_view value = trim_view(line.substr(std::string_view{"PRETTY_NAME="}.size()));
    if (!value.empty() && (value.front() == '"' || value.front() == '\'')) {
      value.remove_prefix(1U);
    }
    if (!value.empty() && (value.back() == '"' || value.back() == '\'')) {
      value.remove_suffix(1U);
    }
    return std::string{value};
  }
  return {};
}

[[nodiscard]] std::string string_or(const Json& value, std::string_view key, std::string fallback) {
  const std::optional<std::string_view> found = value.string_at(key);
  return found.has_value() ? std::string{*found} : std::move(fallback);
}

[[nodiscard]] std::uint64_t uint_or(const Json& value, std::string_view key, std::uint64_t fallback) {
  const std::optional<std::int64_t> found = value.int_at(key);
  if (!found.has_value() || *found < 0) {
    return fallback;
  }
  return static_cast<std::uint64_t>(*found);
}

[[nodiscard]] double real_or(const Json& value, std::string_view key, double fallback) {
  const Json* found = value.find(key);
  if (found == nullptr) {
    return fallback;
  }
  if (const std::optional<double> real = found->as_double(); real.has_value()) {
    return *real;
  }
  if (const std::optional<std::int64_t> integer = found->as_int(); integer.has_value()) {
    return static_cast<double>(*integer);
  }
  return fallback;
}

} // namespace

Result<MemInfo> parse_meminfo(std::string_view text) {
  if (text.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "empty /proc/meminfo");
  }
  MemInfo info{};
  info.total_kb = meminfo_value(text, "MemTotal");
  info.free_kb = meminfo_value(text, "MemFree");
  info.available_kb = meminfo_value(text, "MemAvailable");
  info.buffers_kb = meminfo_value(text, "Buffers");
  info.cached_kb = meminfo_value(text, "Cached");
  info.swap_total_kb = meminfo_value(text, "SwapTotal");
  info.swap_free_kb = meminfo_value(text, "SwapFree");
  if (info.total_kb == 0) {
    return make_error(ErrorOpcode::InvalidArgument, "/proc/meminfo has no MemTotal");
  }
  return info;
}

Result<LoadAverage> parse_loadavg(std::string_view text) {
  std::string_view trimmed = trim_view(text);
  if (trimmed.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "empty /proc/loadavg");
  }
  std::array<std::string_view, 5> fields{};
  std::size_t count = 0;
  std::size_t start = 0;
  while (start < trimmed.size() && count < fields.size()) {
    std::size_t end = trimmed.find(' ', start);
    if (end == std::string_view::npos) {
      end = trimmed.size();
    }
    if (end > start) {
      fields[count] = trimmed.substr(start, end - start);
      count += 1U;
    }
    start = end + 1U;
  }
  if (count < 4U) {
    return make_error(ErrorOpcode::InvalidArgument, "malformed /proc/loadavg");
  }
  Result<std::int64_t> one = parse_milli(fields[0]);
  Result<std::int64_t> five = parse_milli(fields[1]);
  Result<std::int64_t> fifteen = parse_milli(fields[2]);
  if (!one || !five || !fifteen) {
    return make_error(ErrorOpcode::InvalidArgument, "malformed /proc/loadavg numbers");
  }
  LoadAverage average{};
  average.one = milli_to_double(*one);
  average.five = milli_to_double(*five);
  average.fifteen = milli_to_double(*fifteen);
  const std::size_t slash = fields[3].find('/');
  if (slash != std::string_view::npos) {
    const std::string_view running = fields[3].substr(0, slash);
    const std::string_view total = fields[3].substr(slash + 1U);
    average.running = static_cast<std::uint64_t>(std::strtoull(std::string{running}.c_str(), nullptr, 10));
    average.total = static_cast<std::uint64_t>(std::strtoull(std::string{total}.c_str(), nullptr, 10));
  }
  return average;
}

Result<CpuSummary> parse_cpuinfo(std::string_view text) {
  if (text.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "empty /proc/cpuinfo");
  }
  CpuSummary summary{};
  std::uint64_t processors = 0;
  std::uint64_t cpu_cores = 0;
  std::uint64_t sockets = 0;
  for (const std::string_view line : split_lines(text)) {
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
      continue;
    }
    const std::string_view key = trim_view(line.substr(0, colon));
    const std::string_view value = trim_view(line.substr(colon + 1U));
    if (key == "processor") {
      processors += 1U;
      continue;
    }
    if (key == "model name" || key == "Processor" || key == "CPU part") {
      if (summary.model.empty()) {
        summary.model = std::string{value};
      }
      continue;
    }
    if (key == "cpu cores") {
      cpu_cores = static_cast<std::uint64_t>(std::strtoull(std::string{value}.c_str(), nullptr, 10));
      continue;
    }
    if (key == "physical id") {
      sockets += 1U;
    }
  }
  summary.threads = processors;
  if (cpu_cores > 0) {
    summary.cores = sockets > 0 ? cpu_cores * sockets : cpu_cores;
  } else {
    summary.cores = processors;
  }
  return summary;
}

Result<std::uint64_t> parse_uptime(std::string_view text) {
  const std::string_view trimmed = trim_view(text);
  if (trimmed.empty()) {
    return make_error(ErrorOpcode::InvalidArgument, "empty /proc/uptime");
  }
  const std::string_view seconds = trimmed.substr(0, trimmed.find(' '));
  Result<std::int64_t> milli = parse_milli(seconds);
  if (!milli) {
    return make_error(ErrorOpcode::InvalidArgument, "malformed /proc/uptime");
  }
  return static_cast<std::uint64_t>(*milli / 1000);
}

Result<std::string> read_text_file(std::string_view path) {
  const std::string null_terminated{path};
  const int fd = ::open(null_terminated.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return make_last_os_error(ErrorOpcode::IoFailure, "could not open " + std::string{path});
  }
  std::string content;
  std::array<char, 4096> buffer{};
  while (content.size() < k_max_text_file_bytes) {
    const ssize_t read_bytes = ::read(fd, buffer.data(), buffer.size());
    if (read_bytes < 0) {
      if (errno == EINTR) {
        continue;
      }
      const MhpcError error = make_last_os_error(ErrorOpcode::IoFailure, "could not read " + std::string{path});
      ::close(fd);
      return error;
    }
    if (read_bytes == 0) {
      break;
    }
    content.append(buffer.data(), static_cast<std::size_t>(read_bytes));
  }
  ::close(fd);
  return content;
}

HostInfo collect_host_info() {
  HostInfo info{};
  std::array<char, 256> hostname_buffer{};
  if (::gethostname(hostname_buffer.data(), hostname_buffer.size()) == 0) {
    hostname_buffer.back() = '\0';
    info.hostname = std::string{hostname_buffer.data()};
  }
  const char* user = ::getenv("USER");
  if (user != nullptr) {
    info.username = std::string{user};
  }
  utsname uts{};
  if (::uname(&uts) == 0) {
    info.arch = std::string{uts.machine};
    info.kernel = std::string{uts.release};
  }
  const Result<std::string> os_release = read_text_file("/etc/os-release");
  if (os_release) {
    info.os_name = parse_os_release(*os_release);
  }
  const Result<std::string> meminfo = read_text_file("/proc/meminfo");
  if (meminfo) {
    const Result<MemInfo> memory = parse_meminfo(*meminfo);
    if (memory) {
      info.memory_total_mb = memory->total_kb / 1024U;
      info.memory_free_mb = memory->free_kb / 1024U;
      info.memory_available_mb = memory->available_kb / 1024U;
      info.swap_total_mb = memory->swap_total_kb / 1024U;
      info.swap_free_mb = memory->swap_free_kb / 1024U;
    }
  }
  const Result<std::string> loadavg = read_text_file("/proc/loadavg");
  if (loadavg) {
    const Result<LoadAverage> average = parse_loadavg(*loadavg);
    if (average) {
      info.load_1 = average->one;
      info.load_5 = average->five;
      info.load_15 = average->fifteen;
      info.running_processes = average->running;
      info.total_processes = average->total;
    }
  }
  const Result<std::string> cpuinfo = read_text_file("/proc/cpuinfo");
  if (cpuinfo) {
    const Result<CpuSummary> cpu = parse_cpuinfo(*cpuinfo);
    if (cpu) {
      info.cpu_model = cpu->model;
      info.cpu_cores = cpu->cores;
      info.cpu_threads = cpu->threads;
    }
  }
  const Result<std::string> uptime = read_text_file("/proc/uptime");
  if (uptime) {
    const Result<std::uint64_t> seconds = parse_uptime(*uptime);
    if (seconds) {
      info.uptime_sec = *seconds;
    }
  }
  return info;
}

Json host_info_to_json(const HostInfo& info) {
  Json out = Json::object();
  out.set("hostname", Json::string(info.hostname));
  out.set("username", Json::string(info.username));
  out.set("arch", Json::string(info.arch));
  out.set("kernel", Json::string(info.kernel));
  out.set("os_name", Json::string(info.os_name));
  out.set("cpu_model", Json::string(info.cpu_model));
  out.set("cpu_cores", Json::integer(static_cast<std::int64_t>(info.cpu_cores)));
  out.set("cpu_threads", Json::integer(static_cast<std::int64_t>(info.cpu_threads)));
  out.set("load_1", Json::real(info.load_1));
  out.set("load_5", Json::real(info.load_5));
  out.set("load_15", Json::real(info.load_15));
  out.set("running_processes", Json::integer(static_cast<std::int64_t>(info.running_processes)));
  out.set("total_processes", Json::integer(static_cast<std::int64_t>(info.total_processes)));
  out.set("memory_total_mb", Json::integer(static_cast<std::int64_t>(info.memory_total_mb)));
  out.set("memory_free_mb", Json::integer(static_cast<std::int64_t>(info.memory_free_mb)));
  out.set("memory_available_mb", Json::integer(static_cast<std::int64_t>(info.memory_available_mb)));
  out.set("swap_total_mb", Json::integer(static_cast<std::int64_t>(info.swap_total_mb)));
  out.set("swap_free_mb", Json::integer(static_cast<std::int64_t>(info.swap_free_mb)));
  out.set("uptime_sec", Json::integer(static_cast<std::int64_t>(info.uptime_sec)));
  return out;
}

Result<HostInfo> host_info_from_json(const Json& value) {
  if (!value.is_object()) {
    return make_error(ErrorOpcode::InvalidArgument, "host info must be a JSON object");
  }
  HostInfo info{};
  info.hostname = string_or(value, "hostname", {});
  info.username = string_or(value, "username", {});
  info.arch = string_or(value, "arch", {});
  info.kernel = string_or(value, "kernel", {});
  info.os_name = string_or(value, "os_name", {});
  info.cpu_model = string_or(value, "cpu_model", {});
  info.cpu_cores = uint_or(value, "cpu_cores", 0);
  info.cpu_threads = uint_or(value, "cpu_threads", 0);
  info.load_1 = real_or(value, "load_1", 0.0);
  info.load_5 = real_or(value, "load_5", 0.0);
  info.load_15 = real_or(value, "load_15", 0.0);
  info.running_processes = uint_or(value, "running_processes", 0);
  info.total_processes = uint_or(value, "total_processes", 0);
  info.memory_total_mb = uint_or(value, "memory_total_mb", 0);
  info.memory_free_mb = uint_or(value, "memory_free_mb", 0);
  info.memory_available_mb = uint_or(value, "memory_available_mb", 0);
  info.swap_total_mb = uint_or(value, "swap_total_mb", 0);
  info.swap_free_mb = uint_or(value, "swap_free_mb", 0);
  info.uptime_sec = uint_or(value, "uptime_sec", 0);
  return info;
}

} // namespace mhpc
