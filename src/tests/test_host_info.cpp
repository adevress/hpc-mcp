#include <doctest/doctest.h>

#include <string>

#include <mhpc/host_info.hpp>

TEST_CASE("meminfo parsing reads the kernel counters") {
  const std::string text = "MemTotal:       16384000 kB\nMemFree:         1024000 kB\nMemAvailable:    8192000 kB\n"
                           "Buffers:          123456 kB\nCached:          4567890 kB\nSwapTotal:       2097152 kB\n"
                           "SwapFree:        1048576 kB\n";
  const mhpc::Result<mhpc::MemInfo> info = mhpc::parse_meminfo(text);
  REQUIRE(info.has_value());
  CHECK(info->total_kb == 16384000U);
  CHECK(info->free_kb == 1024000U);
  CHECK(info->available_kb == 8192000U);
  CHECK(info->swap_total_kb == 2097152U);
  CHECK(info->swap_free_kb == 1048576U);
  CHECK(!mhpc::parse_meminfo("").has_value());
  CHECK(!mhpc::parse_meminfo("Buffers: 1 kB\n").has_value());
}

TEST_CASE("loadavg parsing handles the three averages and the slash field") {
  const mhpc::Result<mhpc::LoadAverage> average = mhpc::parse_loadavg("0.52 1.25 2.00 3/1024 12345\n");
  REQUIRE(average.has_value());
  CHECK(average->one == doctest::Approx(0.52));
  CHECK(average->five == doctest::Approx(1.25));
  CHECK(average->fifteen == doctest::Approx(2.0));
  CHECK(average->running == 3U);
  CHECK(average->total == 1024U);
  CHECK(!mhpc::parse_loadavg("1.0 2.0").has_value());
  CHECK(!mhpc::parse_loadavg("x 2.0 3.0 1/2 3").has_value());
}

TEST_CASE("cpuinfo parsing counts sockets, cores and threads") {
  const std::string text = "processor\t: 0\nmodel name\t: AMD EPYC 7763\ncpu cores\t: 32\nphysical id\t: 0\n\n"
                           "processor\t: 1\nmodel name\t: AMD EPYC 7763\ncpu cores\t: 32\nphysical id\t: 1\n\n";
  const mhpc::Result<mhpc::CpuSummary> cpu = mhpc::parse_cpuinfo(text);
  REQUIRE(cpu.has_value());
  CHECK(cpu->model == "AMD EPYC 7763");
  CHECK(cpu->threads == 2U);
  CHECK(cpu->cores == 64U);
  CHECK(!mhpc::parse_cpuinfo("").has_value());
}

TEST_CASE("uptime parsing truncates to whole seconds") {
  const mhpc::Result<std::uint64_t> seconds = mhpc::parse_uptime("12345.67 98765.43\n");
  REQUIRE(seconds.has_value());
  CHECK(*seconds == 12345U);
  CHECK(!mhpc::parse_uptime("").has_value());
}

TEST_CASE("host info JSON round-trips") {
  mhpc::HostInfo info{};
  info.hostname = "login01";
  info.username = "alice";
  info.arch = "x86_64";
  info.os_name = "Debian 13";
  info.kernel = "6.12.0";
  info.cpu_model = "AMD EPYC 7763";
  info.cpu_cores = 64U;
  info.cpu_threads = 128U;
  info.load_1 = 1.5;
  info.load_5 = 2.5;
  info.load_15 = 3.5;
  info.memory_total_mb = 262144U;
  info.memory_available_mb = 131072U;
  info.uptime_sec = 3600U;

  const mhpc::Json encoded = mhpc::host_info_to_json(info);
  const mhpc::Result<mhpc::HostInfo> decoded = mhpc::host_info_from_json(encoded);
  REQUIRE(decoded.has_value());
  CHECK(decoded->hostname == "login01");
  CHECK(decoded->arch == "x86_64");
  CHECK(decoded->cpu_cores == 64U);
  CHECK(decoded->cpu_threads == 128U);
  CHECK(decoded->load_1 == doctest::Approx(1.5));
  CHECK(decoded->memory_total_mb == 262144U);
  CHECK(decoded->uptime_sec == 3600U);
  CHECK(!mhpc::host_info_from_json(*mhpc::json_parse("[]")).has_value());
}

TEST_CASE("host info collection never throws on the local host") {
  const mhpc::HostInfo info = mhpc::collect_host_info();
  CHECK(!info.arch.empty());
  CHECK(!info.hostname.empty());
  CHECK(info.cpu_threads >= 1U);
}
