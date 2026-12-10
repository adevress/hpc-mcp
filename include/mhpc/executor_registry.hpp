#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <mhpc/error.hpp>
#include <mhpc/json.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <mhpc/rpc_session.hpp>

namespace mhpc {

/// Server-side registry of the executors currently connected over the tunnel.
class ExecutorRegistry {
public:
  using CallHandler = std::function<void(Result<Json>)>;

  /// Adds (or replaces) an executor and its session; returns a stable id.
  std::string add(ExecutorSummary summary, std::unique_ptr<RpcSession> session);

  void remove(std::string_view executor_id);

  /// Replaces the summary of an existing executor, keeping its session.
  void update_summary(const ExecutorSummary& summary);

  [[nodiscard]] const ExecutorSummary* find(std::string_view executor_id) const noexcept;

  [[nodiscard]] std::vector<ExecutorSummary> summaries() const;

  /// Stable id of every connected executor, in connection order.
  [[nodiscard]] std::vector<std::string> ids() const;

  [[nodiscard]] std::size_t size() const noexcept;

  /// Ping bookkeeping driven by ExecutorMonitor.
  void record_ping_sent(std::string_view executor_id, std::int64_t sent_ms);
  void record_ping_success(std::string_view executor_id, std::int64_t pong_ms, std::int64_t rtt_ms);
  void record_ping_failure(std::string_view executor_id, std::int64_t now_ms);

  /// Issues an RPC on the executor's session and completes the handler later.
  void call(std::string_view executor_id, std::string method, Json params, CallHandler handler,
            std::int64_t timeout_ms = 30000);

private:
  struct Entry {
    ExecutorSummary summary;
    std::unique_ptr<RpcSession> session;
  };
  std::vector<Entry> entries_;
};

} // namespace mhpc
