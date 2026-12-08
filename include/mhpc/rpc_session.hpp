#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <dojio/ring_engine.hpp>
#include <mhpc/error.hpp>
#include <mhpc/json.hpp>
#include <mhpc/rpc_protocol.hpp>
#include <tailpeer/stream.hpp>

namespace mhpc {

/// Transport seam between the RPC mux and the tailpeer tunnel: MockRpcLink
/// implements it in tests, TailpeerRpcLink adapts a tailpeer::TcpStream.
class RpcLink {
public:
  using ReadCallback = std::function<void(dojio::RingEngine&, Result<std::vector<std::byte>>)>;
  using WriteCallback = std::function<void(dojio::RingEngine&, Result<std::uint64_t>)>;

  RpcLink() = default;
  virtual ~RpcLink() = default;
  RpcLink(const RpcLink&) = delete;
  RpcLink& operator=(const RpcLink&) = delete;
  RpcLink(RpcLink&&) = delete;
  RpcLink& operator=(RpcLink&&) = delete;

  virtual void read(dojio::RingEngine& ring, std::uint64_t max_bytes, ReadCallback callback) = 0;
  virtual void write(dojio::RingEngine& ring, std::vector<std::byte> data, WriteCallback callback) = 0;
  virtual void close() = 0;
  [[nodiscard]] virtual std::string peer_id() const = 0;
};

/// Adapter over a tailpeer userspace TCP stream.
class TailpeerRpcLink : public RpcLink {
public:
  explicit TailpeerRpcLink(tailpeer::TcpStream stream);

  void read(dojio::RingEngine& ring, std::uint64_t max_bytes, ReadCallback callback) override;
  void write(dojio::RingEngine& ring, std::vector<std::byte> data, WriteCallback callback) override;
  void close() override;
  [[nodiscard]] std::string peer_id() const override;

private:
  tailpeer::TcpStream stream_;
};

/// Pure request/response correlation core: no I/O, fully unit-testable.
class RpcMuxCore {
public:
  using Handler = std::function<void(Result<Json>)>;

  [[nodiscard]] RpcMessage make_request(std::string method, Json params, Handler handler, std::int64_t now_ms,
                                        std::int64_t timeout_ms);
  [[nodiscard]] RpcMessage make_notification(std::string method, Json params) const;
  [[nodiscard]] RpcMessage make_response_ok(std::uint64_t id, Json result) const;
  [[nodiscard]] RpcMessage make_response_error(std::uint64_t id, MhpcError error) const;

  void handle_message(const RpcMessage& message);
  [[nodiscard]] std::vector<std::uint64_t> expire(std::int64_t now_ms);
  void fail_all(MhpcError error);
  [[nodiscard]] std::size_t pending_count() const noexcept;

private:
  struct Pending {
    std::uint64_t id = 0;
    std::int64_t deadline_ms = 0;
    Handler handler;
  };
  std::uint64_t next_id_ = 1;
  std::vector<Pending> pending_;
};

/// Async RPC session over an RpcLink: frames writes in order and feeds decoded
/// messages back through RpcMuxCore on the RingEngine thread.
class RpcSession {
public:
  using Handler = RpcMuxCore::Handler;
  using NotificationHandler = std::function<void(const RpcMessage&)>;

  RpcSession(dojio::RingEngine& ring, std::unique_ptr<RpcLink> link);
  ~RpcSession();
  RpcSession(RpcSession&&) noexcept;
  RpcSession& operator=(RpcSession&&) noexcept;
  RpcSession(const RpcSession&) = delete;
  RpcSession& operator=(const RpcSession&) = delete;

  void start(NotificationHandler on_notification, std::function<void()> on_closed = {});
  void call(std::string method, Json params, Handler handler, std::int64_t timeout_ms = 30000);
  void notify(std::string method, Json params);
  /// Sends an already-built envelope (used by the executor for responses).
  void send(const RpcMessage& message);
  void close();

  [[nodiscard]] std::string peer_id() const;

private:
  struct State;
  static void notify_closed(dojio::SharedValue<State> state);
  dojio::SharedValue<State> state_;
};

} // namespace mhpc
