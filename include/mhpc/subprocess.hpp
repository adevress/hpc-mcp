#pragma once

#include <bitset>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <dojio/ring_engine.hpp>
#include <mhpc/error.hpp>

namespace mhpc {

/// Bit positions of the subprocess result flags.
struct SubprocessFlag {
  static constexpr std::uint64_t k_truncated = 0;
  static constexpr std::uint64_t k_timed_out = 1;
  static constexpr std::uint64_t k_count = 2;
};

struct SubprocessRequest {
  std::vector<std::string> argv;
  std::string stdin_data;
  std::chrono::milliseconds timeout{15000};
  std::uint64_t max_output_bytes = 4U * 1024U * 1024U;
};

struct SubprocessResult {
  std::int32_t exit_code = 0;
  std::string stdout_text;
  std::string stderr_text;
  std::bitset<SubprocessFlag::k_count> flags{};

  [[nodiscard]] bool flag(std::uint64_t index) const noexcept { return flags.test(static_cast<std::size_t>(index)); }
  void set_flag(std::uint64_t index, bool value) noexcept { flags.set(static_cast<std::size_t>(index), value); }
};

/// Runs a child process without blocking the RingEngine.
class ISubprocessRunner {
public:
  using Callback = std::function<void(dojio::RingEngine&, Result<SubprocessResult>)>;

  ISubprocessRunner() = default;
  virtual ~ISubprocessRunner() = default;
  ISubprocessRunner(const ISubprocessRunner&) = delete;
  ISubprocessRunner& operator=(const ISubprocessRunner&) = delete;

  virtual void run(dojio::RingEngine& ring, SubprocessRequest request, Callback callback) = 0;
};

/// posix_spawn + pipes + dojio async reads: never blocks the engine loop.
class AsyncSubprocessRunner : public ISubprocessRunner {
public:
  AsyncSubprocessRunner() = default;

  void run(dojio::RingEngine& ring, SubprocessRequest request, Callback callback) override;

private:
  struct State;
  static void read_next(dojio::SharedValue<State> state, dojio::FileDescriptor fd, bool is_stdout);
  static void write_stdin(dojio::SharedValue<State> state);
  static void try_reap(dojio::SharedValue<State> state);
  static void finish(dojio::SharedValue<State> state, Result<void> outcome);
};

/// Deterministic runner for unit tests: matches an argv prefix and returns a
/// canned result immediately.
class MockSubprocessRunner : public ISubprocessRunner {
public:
  void add_response(std::vector<std::string> argv_prefix, SubprocessResult result);
  void add_failure(std::vector<std::string> argv_prefix, MhpcError error);

  void run(dojio::RingEngine& ring, SubprocessRequest request, Callback callback) override;

  [[nodiscard]] const std::vector<std::vector<std::string>>& calls() const noexcept { return calls_; }

private:
  struct Canned {
    std::vector<std::string> prefix;
    Result<SubprocessResult> result;
  };
  std::vector<Canned> responses_;
  std::vector<std::vector<std::string>> calls_;
};

} // namespace mhpc
