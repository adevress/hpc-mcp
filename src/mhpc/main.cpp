#include <cstdint>
#include <cstdlib>
#include <exception>
#include <string>
#include <string_view>

#include <cxxopts.hpp>
#include <fmt/format.h>
#include <mhpc/executor_app.hpp>
#include <mhpc/log.hpp>
#include <mhpc/server_app.hpp>
#include <mhpc/version.hpp>

namespace {

[[nodiscard]] std::uint32_t parse_bind_address(std::string_view text) {
  std::uint32_t address = 0;
  std::uint32_t octet = 0;
  int shift = 24;
  for (const char raw : text) {
    if (raw == '.') {
      address |= (octet & 0xFFU) << static_cast<unsigned>(shift);
      shift -= 8;
      octet = 0;
      continue;
    }
    if (raw >= '0' && raw <= '9') {
      octet = octet * 10U + static_cast<std::uint32_t>(raw - '0');
    }
  }
  address |= (octet & 0xFFU);
  return address;
}

void apply_log_level(bool verbose) { mhpc::log_set_level(verbose ? mhpc::LogLevel::Debug : mhpc::LogLevel::Info); }

int run_serve(int argc, char** argv) {
  cxxopts::Options options("mhpc serve", "local MCP + WebGUI server");
  options.add_options()("bind", "HTTP bind IPv4 address", cxxopts::value<std::string>()->default_value("127.0.0.1"))(
      "port", "HTTP port for MCP + WebGUI", cxxopts::value<std::uint16_t>()->default_value("8080"))(
      "region", "tailpeer DERP region id (-1 = lowest latency)", cxxopts::value<std::int64_t>()->default_value("-1"))(
      "derp-map", "custom DERP map JSON URL", cxxopts::value<std::string>()->default_value(""))(
      "no-tunnel", "disable the tailpeer tunnel (GUI/MCP smoke test)")(
      "print-mcp-token", "also print the MCP token to stdout")("verbose", "verbose logging")("help", "print help");
  const cxxopts::ParseResult result = options.parse(argc, argv);
  if (result.count("help") != 0U) {
    fmt::print("{}\n", options.help());
    return 0;
  }
  apply_log_level(result.count("verbose") != 0U);

  mhpc::ServerRunOptions run_options{};
  run_options.bind_address = parse_bind_address(result["bind"].as<std::string>());
  run_options.port = result["port"].as<std::uint16_t>();
  run_options.region_id = result["region"].as<std::int64_t>();
  run_options.derp_map_url = result["derp-map"].as<std::string>();
  run_options.no_tunnel = result.count("no-tunnel") != 0U;
  run_options.print_mcp_token = result.count("print-mcp-token") != 0U;
  run_options.verbose = result.count("verbose") != 0U;
  return mhpc::run_server(run_options);
}

int run_executor_command(int argc, char** argv) {
  cxxopts::Options options("mhpc executor", "remote cluster agent");
  const char* server_env = std::getenv("MHPC_SERVER_ADDR");
  options.add_options()("server", "tailpeer tc... address from `mhpc serve`",
                        cxxopts::value<std::string>()->default_value(server_env != nullptr ? server_env : ""))(
      "name", "human readable executor name", cxxopts::value<std::string>()->default_value(""))(
      "workdir", "initial sandbox working directory", cxxopts::value<std::string>()->default_value(""))(
      "bwrap-path", "bubblewrap binary path", cxxopts::value<std::string>()->default_value("bwrap"))(
      "strict-sandbox", "enforce the sandbox even for WebGUI file browsing")(
      "derp-map", "custom DERP map JSON URL",
      cxxopts::value<std::string>()->default_value(""))("verbose", "verbose logging")("help", "print help");
  const cxxopts::ParseResult result = options.parse(argc, argv);
  if (result.count("help") != 0U) {
    fmt::print("{}\n", options.help());
    return 0;
  }
  apply_log_level(result.count("verbose") != 0U);

  mhpc::ExecutorRunOptions run_options{};
  run_options.server_addr = result["server"].as<std::string>();
  run_options.name = result["name"].as<std::string>();
  run_options.workdir = result["workdir"].as<std::string>();
  run_options.bwrap_path = result["bwrap-path"].as<std::string>();
  run_options.strict_sandbox = result.count("strict-sandbox") != 0U;
  run_options.derp_map_url = result["derp-map"].as<std::string>();
  run_options.verbose = result.count("verbose") != 0U;
  return mhpc::run_executor(run_options);
}

} // namespace

int main(int argc, char** argv) {
  try {
    if (argc >= 2) {
      const std::string_view command = argv[1];
      if (command == "serve") {
        return run_serve(argc - 1, argv + 1);
      }
      if (command == "executor") {
        return run_executor_command(argc - 1, argv + 1);
      }
      if (command == "--version" || command == "-v") {
        fmt::print("mhpc {}\n", mhpc::version_string());
        return 0;
      }
    }
    fmt::print("usage:\n  mhpc serve [options]\n  mhpc executor --server <tc-address> [options]\n"
               "  mhpc --version\n");
    return argc >= 2 ? 1 : 0;
  } catch (const std::exception& error) {
    // cxxopts reports an unknown/malformed option by throwing; report it once.
    fmt::print(stderr, "mhpc: {}\n", error.what());
    return 2;
  }
}
