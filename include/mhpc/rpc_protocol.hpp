#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mhpc/error.hpp>
#include <mhpc/json.hpp>

namespace mhpc {

/// Server <-> executor RPC protocol version, carried by every message.
inline constexpr std::uint32_t k_rpc_protocol_version = 1U;
/// Refuse frames larger than this (protects against a corrupt length prefix).
inline constexpr std::uint32_t k_max_rpc_frame_bytes = 16U * 1024U * 1024U;
/// Tunnel port the executor dials on the server.
inline constexpr std::uint16_t k_rpc_tunnel_port = 4201U;

enum class RpcKind : std::uint8_t {
  Request = 0,
  Response = 1,
  Notification = 2,
};

/// A decoded RPC envelope. A response reuses `id`; error is only meaningful
/// when `ok` is false.
struct RpcMessage {
  RpcKind kind = RpcKind::Request;
  std::uint64_t id = 0;
  std::string method;
  Json params;
  bool ok = true;
  Json result;
  MhpcError error;
};

/// Serializes one message into a length-prefixed frame:
/// [u32 big-endian length][JSON payload].
[[nodiscard]] Result<std::vector<std::byte>> encode_rpc_frame(const RpcMessage& message);

/// Parses one complete frame payload (without the length prefix).
[[nodiscard]] Result<RpcMessage> decode_rpc_payload(std::string_view payload);

/// Incremental frame reassembler; returns every complete message it can decode.
class RpcFrameDecoder {
public:
  /// Appends bytes; returns the decoded messages or the first protocol error.
  [[nodiscard]] Result<std::vector<RpcMessage>> push(std::span<const std::byte> data);

  [[nodiscard]] std::size_t buffered_bytes() const noexcept;

  void clear() noexcept;

private:
  std::vector<std::byte> buffer_;
};

/// Big-endian u32 helpers (exposed for tests).
[[nodiscard]] std::uint32_t read_u32_be(std::span<const std::byte> bytes) noexcept;
void append_u32_be(std::vector<std::byte>& out, std::uint32_t value);

[[nodiscard]] std::string rpc_kind_name(RpcKind kind);

} // namespace mhpc
