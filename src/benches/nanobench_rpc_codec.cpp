#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#define ANKERL_NANOBENCH_IMPLEMENT
#include <nanobench.h>

#include <mhpc/rpc_protocol.hpp>
#include <mhpc/slurm_parser.hpp>

int main() {
  ankerl::nanobench::Bench bench;
  bench.title("mhpc codecs").unit("op");

  mhpc::RpcMessage request{};
  request.kind = mhpc::RpcKind::Request;
  request.id = 1;
  request.method = "slurm.list_partitions";
  request.params.set("executor_id", mhpc::Json::string("executor-1"));
  const mhpc::Result<std::vector<std::byte>> frame = mhpc::encode_rpc_frame(request);
  if (!frame) {
    return 1;
  }

  bench.run("rpc frame encode", [&] {
    const mhpc::Result<std::vector<std::byte>> encoded = mhpc::encode_rpc_frame(request);
    ankerl::nanobench::doNotOptimizeAway(encoded->size());
  });

  bench.run("rpc frame decode", [&] {
    const mhpc::Result<mhpc::RpcMessage> decoded = mhpc::decode_rpc_payload(
        std::string_view{reinterpret_cast<const char*>(frame->data() + 4U), frame->size() - 4U});
    ankerl::nanobench::doNotOptimizeAway(decoded->method.size());
  });

  const std::string sinfo = "debug*|up|1:00:00|4|0/2/2/4|8/64/0/72|1:00:00|100000|gpu:a100:4|\n";
  bench.run("sinfo partition parse", [&] {
    const mhpc::Result<std::vector<mhpc::PartitionInfo>> parsed = mhpc::parse_sinfo_partitions(sinfo);
    ankerl::nanobench::doNotOptimizeAway(parsed->size());
  });

  return 0;
}
