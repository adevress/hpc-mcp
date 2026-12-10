#include <mhpc/executor_registry.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mhpc/crypto_token.hpp>

namespace mhpc {

std::string ExecutorRegistry::add(ExecutorSummary summary, std::unique_ptr<RpcSession> session) {
  if (summary.executor_id.empty()) {
    Result<std::string> id = generate_token(8U);
    summary.executor_id = id ? std::move(*id) : std::string{"executor"};
  }
  const std::string id = summary.executor_id;
  for (Entry& entry : entries_) {
    if (entry.summary.executor_id == id) {
      entry.summary = std::move(summary);
      entry.session = std::move(session);
      return id;
    }
  }
  entries_.push_back(Entry{std::move(summary), std::move(session)});
  return id;
}

void ExecutorRegistry::remove(std::string_view executor_id) {
  for (auto iterator = entries_.begin(); iterator != entries_.end(); iterator += 1) {
    if (iterator->summary.executor_id == executor_id) {
      entries_.erase(iterator);
      return;
    }
  }
}

void ExecutorRegistry::update_summary(const ExecutorSummary& summary) {
  for (Entry& entry : entries_) {
    if (entry.summary.executor_id == summary.executor_id) {
      entry.summary = summary;
      return;
    }
  }
}

const ExecutorSummary* ExecutorRegistry::find(std::string_view executor_id) const noexcept {
  for (const Entry& entry : entries_) {
    if (entry.summary.executor_id == executor_id) {
      return &entry.summary;
    }
  }
  return nullptr;
}

std::vector<ExecutorSummary> ExecutorRegistry::summaries() const {
  std::vector<ExecutorSummary> out;
  out.reserve(entries_.size());
  for (const Entry& entry : entries_) {
    out.push_back(entry.summary);
  }
  return out;
}

std::size_t ExecutorRegistry::size() const noexcept { return entries_.size(); }

std::vector<std::string> ExecutorRegistry::ids() const {
  std::vector<std::string> out;
  out.reserve(entries_.size());
  for (const Entry& entry : entries_) {
    out.push_back(entry.summary.executor_id);
  }
  return out;
}

void ExecutorRegistry::record_ping_sent(std::string_view executor_id, std::int64_t sent_ms) {
  for (Entry& entry : entries_) {
    if (entry.summary.executor_id == executor_id) {
      entry.summary.last_ping_ms = sent_ms;
      return;
    }
  }
}

void ExecutorRegistry::record_ping_success(std::string_view executor_id, std::int64_t pong_ms, std::int64_t rtt_ms) {
  for (Entry& entry : entries_) {
    if (entry.summary.executor_id == executor_id) {
      entry.summary.last_pong_ms = pong_ms;
      entry.summary.ping_rtt_ms = rtt_ms;
      entry.summary.missed_pings = 0U;
      entry.summary.set_flag(ExecutorSummaryFlag::k_ping_ok, true);
      return;
    }
  }
}

void ExecutorRegistry::record_ping_failure(std::string_view executor_id, std::int64_t now_ms) {
  for (Entry& entry : entries_) {
    if (entry.summary.executor_id == executor_id) {
      entry.summary.last_ping_ms = now_ms;
      entry.summary.missed_pings += 1U;
      entry.summary.set_flag(ExecutorSummaryFlag::k_ping_ok, false);
      return;
    }
  }
}

void ExecutorRegistry::call(std::string_view executor_id, std::string method, Json params, CallHandler handler,
                            std::int64_t timeout_ms) {
  for (Entry& entry : entries_) {
    if (entry.summary.executor_id != executor_id) {
      continue;
    }
    if (entry.session == nullptr) {
      handler(make_error(ErrorOpcode::Disconnected, "executor session is gone"));
      return;
    }
    entry.session->call(
        std::move(method), std::move(params),
        [handler = std::move(handler)](Result<Json> result) { handler(std::move(result)); }, timeout_ms);
    return;
  }
  handler(make_error(ErrorOpcode::NotFound, "unknown executor id: " + std::string{executor_id}));
}

} // namespace mhpc
