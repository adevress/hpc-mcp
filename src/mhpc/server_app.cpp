#include <mhpc/server_app.hpp>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include <dojio/ring_engine.hpp>
#include <fmt/format.h>
#include <mhpc/crypto_token.hpp>
#include <mhpc/executor_registry.hpp>
#include <mhpc/http_frontend.hpp>
#include <mhpc/log.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <mhpc/rpc_protocol.hpp>
#include <mhpc/rpc_session.hpp>
#include <tailpeer/addr.hpp>
#include <tailpeer/pmr.hpp>
#include <tailpeer/server.hpp>
#include <tailpeer/stream.hpp>

namespace mhpc {

namespace {

[[nodiscard]] ExecutorSummary summary_from_hello(std::string executor_id, const Json& params) {
  ExecutorSummary summary{};
  summary.executor_id = std::move(executor_id);
  summary.name = std::string{params.string_at("name").value_or(summary.executor_id)};
  summary.hostname = std::string{params.string_at("hostname").value_or("")};
  summary.username = std::string{params.string_at("username").value_or("")};
  summary.arch = std::string{params.string_at("arch").value_or("")};
  summary.slurm_version = std::string{params.string_at("slurm_version").value_or("")};
  summary.bwrap_version = std::string{params.string_at("bwrap_version").value_or("")};
  summary.set_flag(ExecutorSummaryFlag::k_slurm_available, params.bool_at("slurm_available").value_or(false));
  summary.set_flag(ExecutorSummaryFlag::k_bwrap_available, params.bool_at("bwrap_available").value_or(false));
  summary.connected_since_ms = params.int_at("connected_since_ms").value_or(now_ms());
  return summary;
}

} // namespace

int run_server(const ServerRunOptions& options) {
  Result<std::string> gui_token = generate_token(32U);
  Result<std::string> mcp_token = generate_token(32U);
  if (!gui_token || !mcp_token) {
    log_error("could not generate the server tokens");
    return 1;
  }

  HttpFrontend::Options frontend_options{};
  frontend_options.bind_address = options.bind_address;
  frontend_options.port = options.port;
  frontend_options.gui_token = *gui_token;
  frontend_options.mcp_token = *mcp_token;

  auto engine_result = dojio::RingEngine::create();
  if (!engine_result) {
    log_error("could not create the dojio ring engine");
    return 1;
  }
  dojio::RingEngine& ring = **engine_result;
  ExecutorRegistry registry;
  HttpFrontend frontend(ring, registry, frontend_options);
  if (!frontend.start()) {
    log_error("could not start the HTTP frontend on port {}", options.port);
    return 1;
  }

  fmt::print("mhpc server listening on http://127.0.0.1:{}/\n", frontend.port());
  fmt::print("WebGUI token: {}\n", frontend.gui_token());
  if (options.print_mcp_token) {
    fmt::print("MCP token: {}\n", frontend.mcp_token());
  } else {
    fmt::print("MCP token: available in the WebGUI dashboard\n");
  }
  std::fflush(stdout);

  std::unique_ptr<tailpeer::Server> tunnel_server;
  if (!options.no_tunnel) {
    tailpeer::ServerOptions server_options{};
    server_options.region_id = options.region_id;
    server_options.derp_map_url = options.derp_map_url;
    server_options.served_tcp_ports = tailpeer::PmrVector<tailpeer::PortRange>(tailpeer::default_resource());
    server_options.served_tcp_ports.push_back(tailpeer::PortRange{k_rpc_tunnel_port, k_rpc_tunnel_port});

    tailpeer::Result<std::unique_ptr<tailpeer::Server>> created =
        tailpeer::Server::create(ring, std::move(server_options));
    if (!created) {
      log_error("could not create the tailpeer server: {}", created.error().message);
    } else {
      tunnel_server = std::move(*created);
      tunnel_server->set_on_tcp([&registry](dojio::RingEngine& engine, std::uint16_t port, tailpeer::TcpStream stream) {
        if (port != k_rpc_tunnel_port) {
          stream.close();
          return;
        }
        const std::string peer_id = stream.peer_key().to_string();
        ExecutorSummary summary{};
        summary.executor_id = peer_id;
        summary.name = peer_id;
        summary.connected_since_ms = now_ms();
        auto session = std::make_unique<RpcSession>(engine, std::make_unique<TailpeerRpcLink>(std::move(stream)));
        session->start(
            [&registry, peer_id](const RpcMessage& message) {
              if (message.kind == RpcKind::Notification && message.method == "executor.hello") {
                registry.update_summary(summary_from_hello(peer_id, message.params));
              }
            },
            [&registry, peer_id]() {
              registry.remove(peer_id);
              log_info("executor disconnected: {}", peer_id);
            });
        const std::string executor_id = registry.add(std::move(summary), std::move(session));
        log_info("executor connected: {}", executor_id);
      });
      tunnel_server->start([&frontend](dojio::RingEngine&, tailpeer::Result<tailpeer::Addr> address) {
        if (!address) {
          log_error("tailpeer server start failed: {}", address.error().message);
          return;
        }
        frontend.set_tc_address(address->str());
        fmt::print("Executor address: {}\n", address->str());
        std::fflush(stdout);
      });
    }
  }

  ring.process(dojio::RingEngine::ProcessMode::Forever);
  return 0;
}

} // namespace mhpc
