#pragma once

#include <chrono>
#include <cstdint>

#include <dojio/ring_engine.hpp>
#include <mhpc/executor_registry.hpp>

namespace mhpc {

/// Drives the server -> executor liveness probe: every `interval` (10 s by
/// default) it issues one `executor.ping` RPC per connected executor and records
/// the round-trip time or the missed-ping count in the registry.
class ExecutorMonitor {
public:
  ExecutorMonitor(dojio::RingEngine& ring, ExecutorRegistry& registry,
                  std::chrono::milliseconds interval = std::chrono::milliseconds{10000},
                  std::int64_t timeout_ms = 5000);

  /// Arms the first timer; must be called once, after the registry exists.
  void start();

  [[nodiscard]] std::chrono::milliseconds interval() const noexcept;

private:
  struct State {
    dojio::RingEngine* ring = nullptr;
    ExecutorRegistry* registry = nullptr;
    std::chrono::milliseconds interval{10000};
    std::int64_t timeout_ms = 5000;
  };

  static void schedule(dojio::SharedValue<State> state);
  static void ping_all(dojio::SharedValue<State> state);

  dojio::SharedValue<State> state_;
};

} // namespace mhpc
