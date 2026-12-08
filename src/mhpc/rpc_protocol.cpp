#include <mhpc/rpc_protocol.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mhpc {

std::uint32_t read_u32_be(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < 4U) {
    return 0;
  }
  return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[0])) << 24U) |
         (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[1])) << 16U) |
         (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[2])) << 8U) |
         static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[3]));
}

void append_u32_be(std::vector<std::byte>& out, std::uint32_t value) {
  out.push_back(static_cast<std::byte>((value >> 24U) & 0xFFU));
  out.push_back(static_cast<std::byte>((value >> 16U) & 0xFFU));
  out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
  out.push_back(static_cast<std::byte>(value & 0xFFU));
}

std::string rpc_kind_name(RpcKind kind) {
  switch (kind) {
  case RpcKind::Request:
    return "req";
  case RpcKind::Response:
    return "res";
  case RpcKind::Notification:
    return "note";
  }
  return "req";
}

namespace {

[[nodiscard]] Result<RpcKind> parse_kind(std::string_view value) {
  if (value == "req") {
    return RpcKind::Request;
  }
  if (value == "res") {
    return RpcKind::Response;
  }
  if (value == "note") {
    return RpcKind::Notification;
  }
  return make_error(ErrorOpcode::ProtocolError, "unknown RPC kind: " + std::string{value});
}

} // namespace

Result<std::vector<std::byte>> encode_rpc_frame(const RpcMessage& message) {
  Json root = Json::object();
  root.set("v", Json::integer(static_cast<std::int64_t>(k_rpc_protocol_version)));
  root.set("kind", Json::string(rpc_kind_name(message.kind)));
  root.set("id", Json::integer(static_cast<std::int64_t>(message.id)));
  if (message.kind == RpcKind::Request || message.kind == RpcKind::Notification) {
    root.set("method", Json::string(message.method));
    root.set("params", message.params);
  } else {
    root.set("ok", Json::boolean(message.ok));
    if (message.ok) {
      root.set("result", message.result);
    } else {
      Json error = Json::object();
      error.set("code", Json::string(std::string{error_opcode_name(message.error.opcode)}));
      error.set("message", Json::string(message.error.message));
      if (message.error.sys_errno != 0) {
        error.set("errno", Json::integer(static_cast<std::int64_t>(message.error.sys_errno)));
      }
      root.set("error", std::move(error));
    }
  }
  const std::string payload = root.dump();
  if (payload.size() > static_cast<std::size_t>(k_max_rpc_frame_bytes)) {
    return make_error(ErrorOpcode::ProtocolError, "RPC frame exceeds the maximum size");
  }
  std::vector<std::byte> frame;
  frame.reserve(payload.size() + 4U);
  append_u32_be(frame, static_cast<std::uint32_t>(payload.size()));
  for (const char raw : payload) {
    frame.push_back(static_cast<std::byte>(static_cast<unsigned char>(raw)));
  }
  return frame;
}

Result<RpcMessage> decode_rpc_payload(std::string_view payload) {
  Result<Json> root = json_parse(payload);
  if (!root) {
    return root.error();
  }
  if (!root->is_object()) {
    return make_error(ErrorOpcode::ProtocolError, "RPC payload is not a JSON object");
  }
  RpcMessage message{};
  const std::optional<std::int64_t> version = root->int_at("v");
  if (!version.has_value() || *version != static_cast<std::int64_t>(k_rpc_protocol_version)) {
    return make_error(ErrorOpcode::ProtocolError, "unsupported RPC protocol version");
  }
  const std::optional<std::string_view> kind = root->string_at("kind");
  if (!kind.has_value()) {
    return make_error(ErrorOpcode::ProtocolError, "RPC payload is missing kind");
  }
  Result<RpcKind> parsed_kind = parse_kind(*kind);
  if (!parsed_kind) {
    return parsed_kind.error();
  }
  message.kind = *parsed_kind;
  message.id = static_cast<std::uint64_t>(root->int_at("id").value_or(0));
  if (message.kind == RpcKind::Request || message.kind == RpcKind::Notification) {
    const std::optional<std::string_view> method = root->string_at("method");
    if (!method.has_value()) {
      return make_error(ErrorOpcode::ProtocolError, "RPC request is missing method");
    }
    message.method = std::string{*method};
    if (const Json* params = root->find("params"); params != nullptr) {
      message.params = *params;
    }
  } else {
    message.ok = root->bool_at("ok").value_or(false);
    if (message.ok) {
      if (const Json* result = root->find("result"); result != nullptr) {
        message.result = *result;
      }
    } else {
      const Json* error = root->find("error");
      if (error == nullptr || !error->is_object()) {
        return make_error(ErrorOpcode::ProtocolError, "RPC error response is missing the error object");
      }
      const std::optional<std::string_view> code = error->string_at("code");
      message.error.opcode = ErrorOpcode::InternalError;
      message.error.message = std::string{error->string_at("message").value_or("remote error")};
      message.error.sys_errno = static_cast<std::int32_t>(error->int_at("errno").value_or(0));
      if (code.has_value()) {
        // Map the remote opcode name back to the local enum by scanning.
        for (std::uint32_t candidate = 1; candidate <= k_error_opcode_max; candidate += 1) {
          const auto opcode = static_cast<ErrorOpcode>(candidate);
          if (error_opcode_name(opcode) == *code) {
            message.error.opcode = opcode;
            break;
          }
        }
      }
    }
  }
  return message;
}

Result<std::vector<RpcMessage>> RpcFrameDecoder::push(std::span<const std::byte> data) {
  buffer_.insert(buffer_.end(), data.begin(), data.end());
  std::vector<RpcMessage> messages;
  std::size_t offset = 0;
  while (buffer_.size() - offset >= 4U) {
    const std::uint32_t length = read_u32_be(std::span<const std::byte>{buffer_}.subspan(offset, 4U));
    if (length == 0U || length > k_max_rpc_frame_bytes) {
      return make_error(ErrorOpcode::ProtocolError, "invalid RPC frame length");
    }
    if (buffer_.size() - offset - 4U < static_cast<std::size_t>(length)) {
      break;
    }
    const auto begin = buffer_.begin() + static_cast<std::ptrdiff_t>(offset + 4U);
    const std::string payload(reinterpret_cast<const char*>(&*begin), static_cast<std::size_t>(length));
    Result<RpcMessage> decoded = decode_rpc_payload(payload);
    if (!decoded) {
      return decoded.error();
    }
    messages.push_back(std::move(*decoded));
    offset += 4U + static_cast<std::size_t>(length);
  }
  if (offset > 0U) {
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(offset));
  }
  return messages;
}

std::size_t RpcFrameDecoder::buffered_bytes() const noexcept { return buffer_.size(); }

void RpcFrameDecoder::clear() noexcept { buffer_.clear(); }

} // namespace mhpc
