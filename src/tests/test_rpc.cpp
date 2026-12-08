#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mhpc/rpc_protocol.hpp>
#include <mhpc/rpc_session.hpp>

TEST_CASE("rpc frames round trip") {
  mhpc::RpcMessage request{};
  request.kind = mhpc::RpcKind::Request;
  request.id = 42;
  request.method = "slurm.list_partitions";
  request.params.set("executor_id", mhpc::Json::string("abc"));
  const mhpc::Result<std::vector<std::byte>> frame = mhpc::encode_rpc_frame(request);
  REQUIRE(frame.has_value());

  mhpc::RpcFrameDecoder decoder;
  const mhpc::Result<std::vector<mhpc::RpcMessage>> decoded =
      decoder.push(std::span<const std::byte>{frame->data(), frame->size()});
  REQUIRE(decoded.has_value());
  REQUIRE(decoded->size() == 1U);
  CHECK((*decoded)[0].kind == mhpc::RpcKind::Request);
  CHECK((*decoded)[0].id == 42U);
  CHECK((*decoded)[0].method == "slurm.list_partitions");
  CHECK((*decoded)[0].params.string_at("executor_id").value_or("") == "abc");
}

TEST_CASE("rpc decoder reassembles split frames and coalesced frames") {
  mhpc::RpcMessage first{};
  first.kind = mhpc::RpcKind::Notification;
  first.method = "executor.hello";
  mhpc::RpcMessage second{};
  second.kind = mhpc::RpcKind::Response;
  second.id = 7;
  second.ok = true;
  second.result = mhpc::Json::integer(9);

  const mhpc::Result<std::vector<std::byte>> first_frame = mhpc::encode_rpc_frame(first);
  const mhpc::Result<std::vector<std::byte>> second_frame = mhpc::encode_rpc_frame(second);
  REQUIRE(first_frame.has_value());
  REQUIRE(second_frame.has_value());

  mhpc::RpcFrameDecoder decoder;
  // feed the first frame one byte at a time
  for (const std::byte byte : *first_frame) {
    const mhpc::Result<std::vector<mhpc::RpcMessage>> step =
        decoder.push(std::span<const std::byte>{&byte, 1U});
    REQUIRE(step.has_value());
    CHECK(step->size() <= 1U);
  }
  // then both frames coalesced
  std::vector<std::byte> combined = *first_frame;
  combined.insert(combined.end(), second_frame->begin(), second_frame->end());
  const mhpc::Result<std::vector<mhpc::RpcMessage>> decoded =
      decoder.push(std::span<const std::byte>{combined.data(), combined.size()});
  REQUIRE(decoded.has_value());
  CHECK(decoded->size() == 2U);
  CHECK((*decoded)[0].method == "executor.hello");
  CHECK((*decoded)[1].id == 7U);
}

TEST_CASE("rpc decoder rejects an oversized length prefix") {
  std::vector<std::byte> corrupt;
  mhpc::append_u32_be(corrupt, 0xFFFFFFFFU);
  mhpc::RpcFrameDecoder decoder;
  CHECK(!decoder.push(std::span<const std::byte>{corrupt.data(), corrupt.size()}).has_value());
}

TEST_CASE("rpc mux correlates responses by id") {
  mhpc::RpcMuxCore core;
  mhpc::Result<mhpc::Json> received = mhpc::make_error(mhpc::ErrorOpcode::InternalError, "unset");
  const mhpc::RpcMessage request =
      core.make_request("x", mhpc::Json::object(),
                        [&received](mhpc::Result<mhpc::Json> result) { received = std::move(result); }, 1000, 30000);
  CHECK(request.id == 1U);
  CHECK(core.pending_count() == 1U);

  mhpc::RpcMessage response{};
  response.kind = mhpc::RpcKind::Response;
  response.id = request.id;
  response.ok = true;
  response.result = mhpc::Json::string("done");
  core.handle_message(response);
  CHECK(core.pending_count() == 0U);
  REQUIRE(received.has_value());
  CHECK(received->as_string().value_or("") == "done");
}

TEST_CASE("rpc mux expires pending calls past their deadline") {
  mhpc::RpcMuxCore core;
  bool failed = false;
  static_cast<void>(core.make_request("x", mhpc::Json::object(),
                                      [&failed](mhpc::Result<mhpc::Json> result) { failed = !result.has_value(); }, 1000,
                                      10));
  const std::vector<std::uint64_t> expired = core.expire(2000);
  CHECK(expired.size() == 1U);
  CHECK(failed);
  CHECK(core.pending_count() == 0U);
}

TEST_CASE("rpc mux fails every pending call on disconnect") {
  mhpc::RpcMuxCore core;
  int failures = 0;
  for (int index = 0; index < 3; index += 1) {
    static_cast<void>(core.make_request(
        "x", mhpc::Json::object(), [&failures](mhpc::Result<mhpc::Json> result) { failures += result ? 0 : 1; }, 1000,
        30000));
  }
  core.fail_all(mhpc::make_error(mhpc::ErrorOpcode::Disconnected, "closed"));
  CHECK(failures == 3);
  CHECK(core.pending_count() == 0U);
}

TEST_CASE("rpc error responses carry the remote opcode") {
  mhpc::RpcMessage response{};
  response.kind = mhpc::RpcKind::Response;
  response.id = 1;
  response.ok = false;
  response.error = mhpc::make_error(mhpc::ErrorOpcode::PermissionDenied, "denied");
  const mhpc::Result<std::vector<std::byte>> frame = mhpc::encode_rpc_frame(response);
  REQUIRE(frame.has_value());
  const mhpc::Result<mhpc::RpcMessage> decoded =
      mhpc::decode_rpc_payload(std::string_view{reinterpret_cast<const char*>(frame->data() + 4U), frame->size() - 4U});
  REQUIRE(decoded.has_value());
  CHECK(!decoded->ok);
  CHECK(decoded->error.opcode == mhpc::ErrorOpcode::PermissionDenied);
}
