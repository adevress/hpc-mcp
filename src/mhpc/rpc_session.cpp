#include <mhpc/rpc_session.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <dojio/dojio_memory.hpp>
#include <dojio/timer.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <tailpeer/error.hpp>

namespace mhpc {

namespace {

[[nodiscard]] MhpcError to_mhpc_error(const tailpeer::TailpeerError& error) {
  ErrorOpcode opcode = ErrorOpcode::IoFailure;
  switch (error.opcode) {
  case tailpeer::ErrorOpcode::Closed:
  case tailpeer::ErrorOpcode::EndOfFile:
    opcode = ErrorOpcode::Disconnected;
    break;
  case tailpeer::ErrorOpcode::Timeout:
    opcode = ErrorOpcode::Timeout;
    break;
  case tailpeer::ErrorOpcode::InvalidArgument:
    opcode = ErrorOpcode::InvalidArgument;
    break;
  default:
    break;
  }
  return make_errno_error(opcode, error.message.empty() ? std::string{"tailpeer I/O error"} : error.message,
                          error.sys_errno);
}

} // namespace

TailpeerRpcLink::TailpeerRpcLink(tailpeer::TcpStream stream) : stream_(std::move(stream)) {}

void TailpeerRpcLink::read(dojio::RingEngine&, std::uint64_t max_bytes, ReadCallback callback) {
  auto buffer = tailpeer::PmrVector<std::byte>(static_cast<std::size_t>(max_bytes), tailpeer::default_resource());
  stream_.read(
      std::move(buffer),
      [callback = std::move(callback)](
          dojio::RingEngine& ring, tailpeer::Result<dojio::ReadResult<tailpeer::PmrVector<std::byte>>> result) mutable {
        if (!result) {
          callback(ring, tl::unexpected(to_mhpc_error(result.error())));
          return;
        }
        std::vector<std::byte> data(result->buffer.begin(),
                                    result->buffer.begin() + static_cast<std::ptrdiff_t>(result->size));
        callback(ring, std::move(data));
      });
}

void TailpeerRpcLink::write(dojio::RingEngine&, std::vector<std::byte> data, WriteCallback callback) {
  stream_.write(std::move(data), [callback = std::move(callback)](
                                     dojio::RingEngine& ring,
                                     tailpeer::Result<dojio::WriteResult<std::vector<std::byte>>> result) mutable {
    if (!result) {
      callback(ring, tl::unexpected(to_mhpc_error(result.error())));
      return;
    }
    callback(ring, result->size);
  });
}

void TailpeerRpcLink::close() { stream_.close(); }

std::string TailpeerRpcLink::peer_id() const { return stream_.peer_key().to_string(); }

RpcMessage RpcMuxCore::make_request(std::string method, Json params, Handler handler, std::int64_t now_ms,
                                    std::int64_t timeout_ms) {
  RpcMessage message{};
  message.kind = RpcKind::Request;
  message.id = next_id_;
  next_id_ += 1;
  message.method = std::move(method);
  message.params = std::move(params);
  pending_.push_back(Pending{message.id, now_ms + timeout_ms, std::move(handler)});
  return message;
}

RpcMessage RpcMuxCore::make_notification(std::string method, Json params) const {
  RpcMessage message{};
  message.kind = RpcKind::Notification;
  message.id = 0;
  message.method = std::move(method);
  message.params = std::move(params);
  return message;
}

RpcMessage RpcMuxCore::make_response_ok(std::uint64_t id, Json result) const {
  RpcMessage message{};
  message.kind = RpcKind::Response;
  message.id = id;
  message.ok = true;
  message.result = std::move(result);
  return message;
}

RpcMessage RpcMuxCore::make_response_error(std::uint64_t id, MhpcError error) const {
  RpcMessage message{};
  message.kind = RpcKind::Response;
  message.id = id;
  message.ok = false;
  message.error = std::move(error);
  return message;
}

void RpcMuxCore::handle_message(const RpcMessage& message) {
  if (message.kind != RpcKind::Response) {
    return;
  }
  for (auto iterator = pending_.begin(); iterator != pending_.end(); iterator += 1) {
    if (iterator->id != message.id) {
      continue;
    }
    Handler handler = std::move(iterator->handler);
    pending_.erase(iterator);
    if (message.ok) {
      handler(message.result);
    } else {
      handler(tl::unexpected(message.error));
    }
    return;
  }
}

std::vector<std::uint64_t> RpcMuxCore::expire(std::int64_t now_ms) {
  std::vector<std::uint64_t> expired;
  for (auto iterator = pending_.begin(); iterator != pending_.end();) {
    if (iterator->deadline_ms > now_ms) {
      iterator += 1;
      continue;
    }
    const std::uint64_t id = iterator->id;
    Handler handler = std::move(iterator->handler);
    iterator = pending_.erase(iterator);
    expired.push_back(id);
    handler(tl::unexpected(make_error(ErrorOpcode::Timeout, "RPC call timed out")));
  }
  return expired;
}

void RpcMuxCore::fail_all(MhpcError error) {
  std::vector<Pending> pending = std::move(pending_);
  pending_.clear();
  for (Pending& entry : pending) {
    entry.handler(tl::unexpected(error));
  }
}

std::size_t RpcMuxCore::pending_count() const noexcept { return pending_.size(); }

struct RpcSession::State {
  dojio::RingEngine* ring = nullptr;
  std::unique_ptr<RpcLink> link;
  RpcMuxCore core;
  RpcFrameDecoder decoder;
  std::deque<std::vector<std::byte>> write_queue;
  bool writing = false;
  bool closed = false;
  bool close_notified = false;
  NotificationHandler on_notification;
  std::function<void()> on_closed;
  std::function<void()> read_loop;
  std::function<void()> write_loop;
  std::function<void()> expire_loop;
};

RpcSession::RpcSession(dojio::RingEngine& ring, std::unique_ptr<RpcLink> link)
    : state_(dojio::SharedValue<State>::make(std::pmr::get_default_resource())) {
  state_->ring = &ring;
  state_->link = std::move(link);
}

RpcSession::~RpcSession() = default;
RpcSession::RpcSession(RpcSession&&) noexcept = default;
RpcSession& RpcSession::operator=(RpcSession&&) noexcept = default;

void RpcSession::notify_closed(dojio::SharedValue<State> state) {
  if (state->close_notified) {
    return;
  }
  state->close_notified = true;
  if (state->on_closed) {
    state->on_closed();
  }
}

void RpcSession::start(NotificationHandler on_notification, std::function<void()> on_closed) {
  state_->on_notification = std::move(on_notification);
  state_->on_closed = std::move(on_closed);

  state_->write_loop = [state = state_]() {
    if (state->closed || state->writing || state->write_queue.empty() || state->link == nullptr) {
      return;
    }
    state->writing = true;
    std::vector<std::byte> frame = std::move(state->write_queue.front());
    state->write_queue.pop_front();
    state->link->write(*state->ring, std::move(frame), [state](dojio::RingEngine&, Result<std::uint64_t> result) {
      state->writing = false;
      if (!result) {
        state->closed = true;
        state->core.fail_all(result.error());
        notify_closed(state);
        return;
      }
      state->write_loop();
    });
  };

  state_->read_loop = [state = state_]() {
    if (state->closed || state->link == nullptr) {
      return;
    }
    state->link->read(*state->ring, static_cast<std::uint64_t>(64U * 1024U),
                      [state](dojio::RingEngine&, Result<std::vector<std::byte>> result) {
                        if (!result) {
                          if (!state->closed) {
                            state->closed = true;
                            state->core.fail_all(result.error());
                            notify_closed(state);
                          }
                          return;
                        }
                        Result<std::vector<RpcMessage>> messages =
                            state->decoder.push(std::span<const std::byte>{result->data(), result->size()});
                        if (!messages) {
                          state->closed = true;
                          state->core.fail_all(messages.error());
                          notify_closed(state);
                          return;
                        }
                        for (const RpcMessage& message : *messages) {
                          if (message.kind == RpcKind::Response) {
                            state->core.handle_message(message);
                          } else if (state->on_notification) {
                            state->on_notification(message);
                          }
                        }
                        state->read_loop();
                      });
  };

  state_->expire_loop = [state = state_]() {
    if (state->closed) {
      return;
    }
    static_cast<void>(state->core.expire(now_ms()));
    state->ring->submit(dojio::Timer{std::chrono::milliseconds(1000)},
                        [state](dojio::RingEngine&, dojio::Result<dojio::TimeoutResult>) { state->expire_loop(); });
  };

  state_->read_loop();
  state_->expire_loop();
  state_->write_loop();
}

void RpcSession::call(std::string method, Json params, Handler handler, std::int64_t timeout_ms) {
  if (state_->closed) {
    handler(tl::unexpected(make_error(ErrorOpcode::Disconnected, "RPC session is closed")));
    return;
  }
  RpcMessage message =
      state_->core.make_request(std::move(method), std::move(params), std::move(handler), now_ms(), timeout_ms);
  Result<std::vector<std::byte>> frame = encode_rpc_frame(message);
  if (!frame) {
    state_->core.fail_all(frame.error());
    return;
  }
  state_->write_queue.push_back(std::move(*frame));
  state_->write_loop();
}

void RpcSession::notify(std::string method, Json params) {
  RpcMessage message = state_->core.make_notification(std::move(method), std::move(params));
  send(message);
}

void RpcSession::send(const RpcMessage& message) {
  if (state_->closed) {
    return;
  }
  Result<std::vector<std::byte>> frame = encode_rpc_frame(message);
  if (!frame) {
    return;
  }
  state_->write_queue.push_back(std::move(*frame));
  state_->write_loop();
}

void RpcSession::close() {
  if (state_->closed) {
    return;
  }
  state_->closed = true;
  state_->core.fail_all(make_error(ErrorOpcode::Disconnected, "RPC session closed"));
  notify_closed(state_);
  if (state_->link != nullptr) {
    state_->link->close();
  }
}

std::string RpcSession::peer_id() const {
  if (state_->link == nullptr) {
    return {};
  }
  return state_->link->peer_id();
}

} // namespace mhpc
