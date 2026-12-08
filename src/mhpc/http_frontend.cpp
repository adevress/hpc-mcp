#include <mhpc/http_frontend.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <dojio/dojio_memory.hpp>
#include <fmt/format.h>
#include <kiwaii/http/message.hpp>
#include <mhpc/crypto_token.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <mhpc/version.hpp>
#include <mhpc/web_assets.hpp>
#include <mhpc/web_gui.hpp>

namespace mhpc {

namespace {

using kiwaii::http::Request;
using kiwaii::http::RequestResponder;
using kiwaii::http::Response;
using HttpStatus = kiwaii::http::Status;

[[nodiscard]] std::string_view method_name(kiwaii::http::Method method) {
  switch (method) {
  case kiwaii::http::Method::Get:
    return "GET";
  case kiwaii::http::Method::Post:
    return "POST";
  case kiwaii::http::Method::Delete:
    return "DELETE";
  case kiwaii::http::Method::Put:
    return "PUT";
  default:
    return "OTHER";
  }
}

[[nodiscard]] int hex_value(char raw) {
  if (raw >= '0' && raw <= '9') {
    return raw - '0';
  }
  if (raw >= 'a' && raw <= 'f') {
    return raw - 'a' + 10;
  }
  if (raw >= 'A' && raw <= 'F') {
    return raw - 'A' + 10;
  }
  return -1;
}

[[nodiscard]] std::string url_decode(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (std::size_t index = 0; index < value.size(); index += 1) {
    const char raw = value[index];
    if (raw == '%' && index + 2U < value.size()) {
      const int high = hex_value(value[index + 1U]);
      const int low = hex_value(value[index + 2U]);
      if (high >= 0 && low >= 0) {
        out.push_back(static_cast<char>((high << 4) | low));
        index += 2U;
        continue;
      }
    }
    out.push_back(raw == '+' ? ' ' : raw);
  }
  return out;
}

[[nodiscard]] std::vector<std::pair<std::string, std::string>> parse_form(std::string_view body) {
  std::vector<std::pair<std::string, std::string>> fields;
  std::size_t start = 0;
  while (start <= body.size()) {
    const std::size_t end = body.find('&', start);
    const std::string_view pair =
        body.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    const std::size_t equals = pair.find('=');
    if (equals != std::string_view::npos) {
      fields.emplace_back(url_decode(pair.substr(0, equals)), url_decode(pair.substr(equals + 1U)));
    }
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1U;
  }
  return fields;
}

[[nodiscard]] std::string form_value(const std::vector<std::pair<std::string, std::string>>& fields,
                                     std::string_view key) {
  for (const auto& field : fields) {
    if (field.first == key) {
      return field.second;
    }
  }
  return {};
}

[[nodiscard]] std::optional<std::string_view> query_param(std::string_view query, std::string_view key) {
  std::size_t start = 0;
  while (start <= query.size()) {
    const std::size_t end = query.find('&', start);
    const std::string_view pair =
        query.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    const std::size_t equals = pair.find('=');
    if (equals != std::string_view::npos && pair.substr(0, equals) == key) {
      return pair.substr(equals + 1U);
    }
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1U;
  }
  return std::nullopt;
}

[[nodiscard]] std::string cookie_value(const Request& request, std::string_view name) {
  const std::optional<std::string_view> cookie = request.header("cookie");
  if (!cookie.has_value()) {
    return {};
  }
  std::size_t start = 0;
  while (start <= cookie->size()) {
    const std::size_t end = cookie->find(';', start);
    std::string_view pair =
        cookie->substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    while (!pair.empty() && pair.front() == ' ') {
      pair.remove_prefix(1U);
    }
    const std::size_t equals = pair.find('=');
    if (equals != std::string_view::npos && pair.substr(0, equals) == name) {
      return std::string{pair.substr(equals + 1U)};
    }
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1U;
  }
  return {};
}

[[nodiscard]] std::string bearer_token(const Request& request) {
  const std::optional<std::string_view> header = request.header("authorization");
  if (!header.has_value()) {
    return {};
  }
  constexpr std::string_view prefix = "Bearer ";
  if (header->size() <= prefix.size() || header->substr(0, prefix.size()) != prefix) {
    return {};
  }
  return std::string{header->substr(prefix.size())};
}

void respond_text(RequestResponder& respond, HttpStatus status, std::string body,
                  std::string_view content_type = "text/plain; charset=utf-8") {
  Response out = Response::make(status, body, content_type);
  respond(std::move(out));
}

void respond_json(RequestResponder& respond, HttpStatus status, const Json& body,
                  const std::optional<std::pair<std::string, std::string>>& extra_header = std::nullopt) {
  Response out = Response::make(status, body.dump(), "application/json; charset=utf-8");
  if (extra_header.has_value()) {
    out.headers.set(extra_header->first, extra_header->second);
  }
  respond(std::move(out));
}

[[nodiscard]] Json error_json(ErrorOpcode opcode, std::string_view message) {
  Json out = Json::object();
  out.set("error", Json::string(std::string{error_opcode_name(opcode)}));
  out.set("message", Json::string(std::string{message}));
  return out;
}

[[nodiscard]] std::vector<std::string> path_segments(std::string_view path) {
  std::vector<std::string> segments;
  std::size_t start = 0;
  while (start < path.size()) {
    while (start < path.size() && path[start] == '/') {
      start += 1;
    }
    std::size_t end = path.find('/', start);
    if (end == std::string_view::npos) {
      end = path.size();
    }
    if (end > start) {
      segments.emplace_back(path.substr(start, end - start));
    }
    start = end;
  }
  return segments;
}

[[nodiscard]] std::string json_pre(const Json& value) {
  return fmt::format("<pre>{}</pre>", html_escape(value.dump(2U)));
}

} // namespace

HttpFrontend::HttpFrontend(dojio::RingEngine& ring, ExecutorRegistry& registry, Options options)
    : ring_(ring), registry_(registry), options_(std::move(options)) {}

bool HttpFrontend::start() {
  const dojio::Ipv4Endpoint endpoint{options_.bind_address, options_.port};
  server_ = std::make_unique<kiwaii::http::HttpServer>(
      ring_, endpoint,
      [this](const Request& request, RequestResponder respond) { handle(request, std::move(respond)); },
      kiwaii::http::ServerOptions{});
  return server_->start();
}

void HttpFrontend::stop() {
  if (server_ != nullptr) {
    server_->stop();
  }
}

std::uint16_t HttpFrontend::port() const { return server_ != nullptr ? server_->port() : 0; }

void HttpFrontend::set_tc_address(std::string tc_address) { tc_address_ = std::move(tc_address); }

std::string HttpFrontend::rotate_mcp_token() {
  Result<std::string> token = generate_token(32U);
  if (token) {
    options_.mcp_token = *token;
  }
  return options_.mcp_token;
}

void HttpFrontend::handle(const Request& request, RequestResponder respond) {
  const std::string_view path = request.path();
  if (path == "/mcp") {
    handle_mcp(request, std::move(respond));
    return;
  }
  if (path == "/assets/htmx.min.js") {
    Response out =
        Response::make(HttpStatus::Ok, std::string{web_assets::k_htmx_js}, "application/javascript; charset=utf-8");
    out.headers.set("Cache-Control", "public, max-age=86400");
    respond(std::move(out));
    return;
  }
  if (path == "/assets/style.css") {
    Response out = Response::make(HttpStatus::Ok, std::string{web_assets::k_style_css}, "text/css; charset=utf-8");
    out.headers.set("Cache-Control", "public, max-age=86400");
    respond(std::move(out));
    return;
  }
  handle_gui(request, std::move(respond));
}

void HttpFrontend::handle_mcp(const Request& request, RequestResponder respond) {
  const std::string token = bearer_token(request);
  if (token.empty() || !token_equals(token, options_.mcp_token)) {
    Response out = Response::make(HttpStatus::Unauthorized,
                                  error_json(ErrorOpcode::Unauthorized, "missing or invalid MCP token").dump(),
                                  "application/json; charset=utf-8");
    out.headers.set("WWW-Authenticate", "Bearer realm=\"mhpc-mcp\"");
    respond(std::move(out));
    return;
  }
  const std::string_view method = method_name(request.method);
  if (method == "GET") {
    Response out = Response::make(HttpStatus::MethodNotAllowed,
                                  error_json(ErrorOpcode::InvalidArgument, "the SSE stream is deferred").dump(),
                                  "application/json; charset=utf-8");
    out.headers.set("Allow", "POST, DELETE");
    respond(std::move(out));
    return;
  }
  if (method == "DELETE") {
    const std::string session_id{request.header("mcp-session-id").value_or("")};
    static_cast<void>(sessions_.remove(session_id));
    Response out = Response::make(HttpStatus::NoContent, "", "application/json");
    respond(std::move(out));
    return;
  }
  if (method != "POST") {
    respond_text(respond, HttpStatus::MethodNotAllowed, "method not allowed");
    return;
  }

  Result<Json> root = json_parse(std::string_view{request.body.data(), request.body.size()});
  if (!root) {
    respond_json(respond, HttpStatus::Ok, jsonrpc_error(Json::null(), k_jsonrpc_parse_error, "parse error"));
    return;
  }
  Result<JsonRpcRequest> rpc = parse_jsonrpc_request(*root);
  if (!rpc) {
    Json id = Json::null();
    if (const Json* found = root->find("id"); found != nullptr) {
      id = *found;
    }
    respond_json(respond, HttpStatus::Ok, jsonrpc_error(id, k_jsonrpc_invalid_request, "invalid request"));
    return;
  }

  const Json id = rpc->id.value_or(Json::null());

  if (rpc->method == "initialize") {
    std::string client_name;
    if (const Json* params = rpc->params.find("clientInfo"); params != nullptr) {
      client_name = std::string{params->string_at("name").value_or("")};
    }
    Result<McpSession> session = sessions_.create("2025-03-26", client_name);
    if (!session) {
      respond_json(respond, HttpStatus::Ok, jsonrpc_error(id, k_jsonrpc_internal_error, "session creation failed"));
      return;
    }
    respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_initialize_result(version_string())),
                 std::make_pair(std::string{"Mcp-Session-Id"}, session->id));
    return;
  }

  if (rpc->is_notification()) {
    Response out = Response::make(HttpStatus::Accepted, "", "application/json");
    respond(std::move(out));
    return;
  }

  const std::string session_id{request.header("mcp-session-id").value_or("")};
  if (sessions_.get(session_id) == nullptr) {
    respond_json(respond, HttpStatus::NotFound, error_json(ErrorOpcode::NotFound, "unknown or expired MCP session"));
    return;
  }

  if (rpc->method == "ping") {
    respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, Json::object()));
    return;
  }
  if (rpc->method == "tools/list") {
    respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tools_list_result()));
    return;
  }
  if (rpc->method == "tools/call") {
    const std::optional<std::string_view> name = rpc->params.string_at("name");
    if (!name.has_value()) {
      respond_json(respond, HttpStatus::Ok, jsonrpc_error(id, k_jsonrpc_invalid_params, "tools/call requires a name"));
      return;
    }
    Json arguments = Json::object();
    if (const Json* args = rpc->params.find("arguments"); args != nullptr) {
      arguments = *args;
    }
    Result<ToolPlan> plan = plan_tool_call(*name, arguments, registry_.summaries());
    if (!plan) {
      respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tool_error(error_to_string(plan.error()))));
      return;
    }
    if (plan->kind == ToolPlanKind::LocalListExecutors) {
      Json list = Json::array();
      for (const ExecutorSummary& summary : registry_.summaries()) {
        list.push_back(executor_summary_to_json(summary));
      }
      Json result = Json::object();
      result.set("executors", std::move(list));
      respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tool_success(result)));
      return;
    }
    registry_.call(plan->executor_id, plan->rpc_method, plan->rpc_params,
                   [respond = std::move(respond), id](Result<Json> result) mutable {
                     if (!result) {
                       respond_json(respond, HttpStatus::Ok,
                                    jsonrpc_result(id, mcp_tool_error(error_to_string(result.error()))));
                       return;
                     }
                     respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tool_success(*result)));
                   },
                   30000);
    return;
  }

  respond_json(respond, HttpStatus::Ok, jsonrpc_error(id, k_jsonrpc_method_not_found, "method not found"));
}

void HttpFrontend::handle_gui(const Request& request, RequestResponder respond) {
  const std::string_view path = request.path();
  const std::string_view query = request.query();
  const std::string_view method = method_name(request.method);
  const std::string cookie = cookie_value(request, "mhpc_gui_session");
  const bool authorized =
      token_equals(cookie, options_.gui_token) || token_equals(bearer_token(request), options_.gui_token);

  if (path == "/login") {
    if (method == "POST") {
      const std::vector<std::pair<std::string, std::string>> fields =
          parse_form(std::string_view{request.body.data(), request.body.size()});
      if (token_equals(form_value(fields, "token"), options_.gui_token)) {
        Response out = Response::make(HttpStatus::SeeOther, "", "text/html");
        out.headers.set("Location", "/");
        out.headers.set("Set-Cookie",
                        "mhpc_gui_session=" + options_.gui_token + "; HttpOnly; SameSite=Strict; Path=/");
        respond(std::move(out));
        return;
      }
      respond_text(respond, HttpStatus::Unauthorized, render_login_page("invalid token"), "text/html; charset=utf-8");
      return;
    }
    respond_text(respond, HttpStatus::Ok, render_login_page(""), "text/html; charset=utf-8");
    return;
  }

  if (path == "/logout") {
    Response out = Response::make(HttpStatus::SeeOther, "", "text/html");
    out.headers.set("Location", "/login");
    out.headers.set("Set-Cookie", "mhpc_gui_session=; Max-Age=0; Path=/");
    respond(std::move(out));
    return;
  }

  if (!authorized) {
    if (path == "/" || path.rfind("/ui/", 0U) == 0U) {
      Response out = Response::make(HttpStatus::SeeOther, "", "text/html");
      out.headers.set("Location", "/login");
      respond(std::move(out));
      return;
    }
    respond_text(respond, HttpStatus::Unauthorized, "unauthorized");
    return;
  }

  if (path == "/") {
    DashboardView view{};
    view.http_url = fmt::format("http://127.0.0.1:{}", port());
    view.mcp_token = options_.mcp_token;
    view.tc_address = tc_address_;
    view.executors = registry_.summaries();
    respond_text(respond, HttpStatus::Ok, render_dashboard_page(view), "text/html; charset=utf-8");
    return;
  }
  if (path == "/ui/executors") {
    respond_text(respond, HttpStatus::Ok, render_executor_table(registry_.summaries()), "text/html; charset=utf-8");
    return;
  }
  if (path == "/ui/sandbox-row") {
    respond_text(respond, HttpStatus::Ok, render_sandbox_row(), "text/html; charset=utf-8");
    return;
  }
  if (path == "/ui/mcp-token/rotate" && method == "POST") {
    const std::string token = rotate_mcp_token();
    respond_text(respond, HttpStatus::Ok, fmt::format("<pre id=\"mcp-token\">{}</pre>", html_escape(token)),
                 "text/html; charset=utf-8");
    return;
  }

  const std::vector<std::string> segments = path_segments(path);
  if (segments.size() >= 3U && segments[0] == "ui" && segments[1] == "executors") {
    const std::string& executor_id = segments[2];
    if (segments.size() == 4U && segments[3] == "disconnect" && method == "POST") {
      registry_.remove(executor_id);
      respond_text(respond, HttpStatus::Ok, render_executor_table(registry_.summaries()), "text/html; charset=utf-8");
      return;
    }
    if (segments.size() == 3U) {
      ResourcesView view{};
      view.executor_id = executor_id;
      respond_text(respond, HttpStatus::Ok, render_resources_fragment(view), "text/html; charset=utf-8");
      return;
    }

    if (segments.size() == 4U && segments[3] == "resources") {
      struct ResourcesState {
        Json payload = Json::object();
        int pending = 2;
        RequestResponder respond;
      };
      auto state = dojio::SharedValue<ResourcesState>::make(std::pmr::get_default_resource());
      state->respond = std::move(respond);
      registry_.call(executor_id, "slurm.list_partitions", Json::object(), [state](Result<Json> result) {
        state->payload.set("partitions", result ? *result : Json::object());
        state->pending -= 1;
        if (state->pending == 0) {
          respond_text(state->respond, HttpStatus::Ok, json_pre(state->payload), "text/html; charset=utf-8");
        }
      });
      registry_.call(executor_id, "slurm.list_nodes", Json::object(), [state](Result<Json> result) {
        state->payload.set("nodes", result ? *result : Json::object());
        state->pending -= 1;
        if (state->pending == 0) {
          respond_text(state->respond, HttpStatus::Ok, json_pre(state->payload), "text/html; charset=utf-8");
        }
      });
      return;
    }
    if (segments.size() == 4U && segments[3] == "files") {
      Json params = Json::object();
      const std::optional<std::string_view> requested = query_param(query, "path");
      params.set("path", Json::string(requested.has_value() ? std::string{*requested} : std::string{}));
      registry_.call(executor_id, "fs.list", std::move(params), [respond = std::move(respond)](Result<Json> result) mutable {
        if (!result) {
          respond_text(respond, HttpStatus::InternalServerError, error_to_string(result.error()));
          return;
        }
        respond_text(respond, HttpStatus::Ok, json_pre(*result), "text/html; charset=utf-8");
      });
      return;
    }
    if (segments.size() == 4U && segments[3] == "sandbox") {
      if (method == "POST") {
        Json params = Json::object();
        const std::vector<std::pair<std::string, std::string>> fields =
            parse_form(std::string_view{request.body.data(), request.body.size()});
        params.set("working_dir", Json::string(form_value(fields, "working_dir")));
        registry_.call(executor_id, "sandbox.set_policy", std::move(params),
                       [respond = std::move(respond)](Result<Json> result) mutable {
                         if (!result) {
                           respond_text(respond, HttpStatus::InternalServerError, error_to_string(result.error()));
                           return;
                         }
                         respond_text(respond, HttpStatus::Ok, json_pre(*result), "text/html; charset=utf-8");
                       });
        return;
      }
      registry_.call(executor_id, "sandbox.get_policy", Json::object(),
                     [respond = std::move(respond)](Result<Json> result) mutable {
                       if (!result) {
                         respond_text(respond, HttpStatus::InternalServerError, error_to_string(result.error()));
                         return;
                       }
                       respond_text(respond, HttpStatus::Ok, json_pre(*result), "text/html; charset=utf-8");
                     });
      return;
    }
    if (segments.size() == 4U && segments[3] == "jobs") {
      registry_.call(executor_id, "slurm.list_jobs", Json::object(),
                     [respond = std::move(respond)](Result<Json> result) mutable {
                       if (!result) {
                         respond_text(respond, HttpStatus::InternalServerError, error_to_string(result.error()));
                         return;
                       }
                       respond_text(respond, HttpStatus::Ok, json_pre(*result), "text/html; charset=utf-8");
                     });
      return;
    }
    if (segments.size() == 5U && segments[3] == "nodes") {
      Json params = Json::object();
      params.set("node_name", Json::string(segments[4]));
      registry_.call(executor_id, "slurm.get_node_hardware", std::move(params),
                     [respond = std::move(respond)](Result<Json> result) mutable {
                       if (!result) {
                         respond_text(respond, HttpStatus::InternalServerError, error_to_string(result.error()));
                         return;
                       }
                       respond_text(respond, HttpStatus::Ok, json_pre(*result), "text/html; charset=utf-8");
                     });
      return;
    }
  }

  respond_text(respond, HttpStatus::NotFound, "not found");
}

} // namespace mhpc
