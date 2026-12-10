#include <mhpc/executor_monitor.hpp>

#include <chrono>
#include <cstdint>
#include <memory_resource>
#include <string>
#include <utility>
#include <vector>

#include <dojio/timer.hpp>
#include <mhpc/log.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <mhpc/rpc_protocol.hpp>

namespace mhpc {

ExecutorMonitor::ExecutorMonitor(dojio::RingEngine& ring, ExecutorRegistry& registry,
                                 std::chrono::milliseconds interval, std::int64_t timeout_ms) {
  state_ = dojio::SharedValue<State>::make(std::pmr::get_default_resource());
  state_->ring = &ring;
  state_->registry = &registry;
  state_->interval = interval;
  state_->timeout_ms = timeout_ms;
}

std::chrono::milliseconds ExecutorMonitor::interval() const noexcept { return state_->interval; }

void ExecutorMonitor::start() { schedule(state_); }

void ExecutorMonitor::schedule(dojio::SharedValue<State> state) {
  state->ring->submit(dojio::Timer{state->interval},
                      [state](dojio::RingEngine&, dojio::Result<dojio::TimeoutResult>) { ping_all(state); });
}

void ExecutorMonitor::ping_all(dojio::SharedValue<State> state) {
  const std::vector<std::string> ids = state->registry->ids();
  for (const std::string& executor_id : ids) {
    const std::int64_t sent_ms = now_ms();
    state->registry->record_ping_sent(executor_id, sent_ms);
    log_debug("ping -> executor {} (sent at {} ms)", executor_id, sent_ms);
    state->registry->call(
        executor_id, "executor.ping", Json::object(),
        [state, executor_id, sent_ms](Result<Json> result) {
          const std::int64_t received_ms = now_ms();
          if (!result) {
            state->registry->record_ping_failure(executor_id, received_ms);
            const ExecutorSummary* summary = state->registry->find(executor_id);
            const std::uint64_t missed = summary != nullptr ? summary->missed_pings : 0U;
            log_warn("ping {} failed ({} missed): {}", executor_id, missed, error_to_string(result.error()));
            return;
          }
          const std::int64_t rtt_ms = received_ms - sent_ms;
          state->registry->record_ping_success(executor_id, received_ms, rtt_ms);
          log_debug("pong <- executor {} in {} ms", executor_id, rtt_ms);
        },
        state->timeout_ms);
  }
  schedule(state);
}

} // namespace mhpc
