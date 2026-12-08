#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <dojio/ring_engine.hpp>
#include <kiwaii/http/server.hpp>
#include <mhpc/executor_registry.hpp>

namespace mhpc {

/// The single HTTP port of `mhpc serve`: it exposes the Streamable-HTTP MCP
/// endpoint (/mcp) and the HTMX WebGUI (/ and /ui/*).
class HttpFrontend {
public:
  struct Options {
    std::uint32_t bind_address = 0x7F000001U; // 127.0.0.1, host byte order
    std::uint16_t port = 8080;
    std::string gui_token;
    std::string mcp_token;
  };

  HttpFrontend(dojio::RingEngine& ring, ExecutorRegistry& registry, Options options);

  [[nodiscard]] bool start();
  void stop();
  [[nodiscard]] std::uint16_t port() const;

  void set_tc_address(std::string tc_address);
  [[nodiscard]] std::string rotate_mcp_token();
  [[nodiscard]] const std::string& mcp_token() const noexcept { return options_.mcp_token; }
  [[nodiscard]] const std::string& gui_token() const noexcept { return options_.gui_token; }

private:
  void handle(const kiwaii::http::Request& request, kiwaii::http::RequestResponder respond);
  void handle_mcp(const kiwaii::http::Request& request, kiwaii::http::RequestResponder respond);
  void handle_gui(const kiwaii::http::Request& request, kiwaii::http::RequestResponder respond);

  dojio::RingEngine& ring_;
  ExecutorRegistry& registry_;
  Options options_;
  std::string tc_address_;
  McpSessionStore sessions_;
  std::unique_ptr<kiwaii::http::HttpServer> server_;
};

} // namespace mhpc
