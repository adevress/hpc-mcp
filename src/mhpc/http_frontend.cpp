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
#include <mhpc/access_control.hpp>
#include <mhpc/crypto_token.hpp>
#include <mhpc/host_info.hpp>
#include <mhpc/log.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <mhpc/slurm_client.hpp>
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

using FormFields = std::vector<std::pair<std::string, std::string>>;

[[nodiscard]] FormFields parse_form(std::string_view body) {
  FormFields fields;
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

[[nodiscard]] std::string form_value(const FormFields& fields, std::string_view key) {
  for (const auto& field : fields) {
    if (field.first == key) {
      return field.second;
    }
  }
  return {};
}

[[nodiscard]] std::vector<std::string> form_values(const FormFields& fields, std::string_view key) {
  std::vector<std::string> values;
  for (const auto& field : fields) {
    if (field.first == key) {
      values.push_back(field.second);
    }
  }
  return values;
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
    std::string_view pair = cookie->substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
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

[[nodiscard]] std::string parent_path(std::string_view path) {
  if (path.empty() || path == "/") {
    return "/";
  }
  const std::size_t slash = path.rfind('/');
  if (slash == std::string_view::npos || slash == 0U) {
    return "/";
  }
  return std::string{path.substr(0, slash)};
}

[[nodiscard]] Result<FileBrowserView> file_browser_from_json(std::string executor_id, const Json& value) {
  if (!value.is_object()) {
    return make_error(ErrorOpcode::ProtocolError, "fs.list returned a non-object payload");
  }
  FileBrowserView view{};
  view.executor_id = std::move(executor_id);
  view.path = std::string{value.string_at("path").value_or("/")};
  view.parent = parent_path(view.path);
  const Json* entries = value.find("entries");
  if (entries == nullptr || !entries->is_array()) {
    return make_error(ErrorOpcode::ProtocolError, "fs.list returned no entries array");
  }
  for (const Json& item : entries->array_items()) {
    FileEntryView entry{};
    entry.name = std::string{item.string_at("name").value_or("")};
    entry.type = std::string{item.string_at("type").value_or("")};
    entry.mode_octal = std::string{item.string_at("mode_octal").value_or("")};
    entry.size = static_cast<std::uint64_t>(item.int_at("size").value_or(0));
    entry.mtime_sec = item.int_at("mtime_sec").value_or(0);
    view.entries.push_back(std::move(entry));
  }
  return view;
}

[[nodiscard]] ExecutorProfile profile_or_default(const ExecutorProfileStore& profiles, std::string_view executor_id) {
  const ExecutorProfile* profile = profiles.find(executor_id);
  return profile != nullptr ? *profile : ExecutorProfile{};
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
  // No MCP token exists until the operator creates one in the WebGUI: with an
  // empty store every request is rejected.
  const McpTokenRecord* const token = tokens_.authenticate(bearer_token(request));
  if (token == nullptr) {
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
    log_debug("mcp session {} opened for client '{}' (token '{}')", session->id, client_name, token->label);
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

    // Only the executors bound to this token are visible to the agent.
    std::vector<ExecutorSummary> permitted;
    for (const ExecutorSummary& summary : registry_.summaries()) {
      if (token->allows(summary.executor_id)) {
        permitted.push_back(summary);
      }
    }

    if (permitted.empty() && *name != "cluster_list_executors") {
      respond_json(respond, HttpStatus::Ok,
                   jsonrpc_result(id, mcp_tool_error("this MCP token is not authorized for any connected executor")));
      return;
    }
    Result<ToolPlan> plan = plan_tool_call(*name, arguments, permitted);
    if (!plan) {
      respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tool_error(error_to_string(plan.error()))));
      return;
    }
    if (plan->kind == ToolPlanKind::LocalListExecutors) {
      Json list = Json::array();
      for (const ExecutorSummary& summary : permitted) {
        list.push_back(executor_summary_to_json(summary));
      }
      Json result = Json::object();
      result.set("executors", std::move(list));
      respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tool_success(result)));
      return;
    }
    if (!token->allows(plan->executor_id)) {
      respond_json(
          respond, HttpStatus::Ok,
          jsonrpc_result(id, mcp_tool_error("this MCP token is not authorized for executor " + plan->executor_id)));
      return;
    }

    const ExecutorProfile profile = profile_or_default(profiles_, plan->executor_id);
    Status allowed = apply_profile_to_tool_call(plan->tool_name, profile, plan->rpc_params);
    if (!allowed) {
      respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tool_error(error_to_string(allowed.error()))));
      return;
    }

    log_debug("mcp tool {} -> executor {} via {} (token '{}')", plan->tool_name, plan->executor_id, plan->rpc_method,
              token->label);
    registry_.call(
        plan->executor_id, plan->rpc_method, plan->rpc_params,
        [respond = std::move(respond), id](Result<Json> result) mutable {
          if (!result) {
            respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tool_error(error_to_string(result.error()))));
            return;
          }
          respond_json(respond, HttpStatus::Ok, jsonrpc_result(id, mcp_tool_success(*result)));
        },
        30000);
    return;
  }

  respond_json(respond, HttpStatus::Ok, jsonrpc_error(id, k_jsonrpc_method_not_found, "method not found"));
}

void HttpFrontend::handle_executor_page(std::string executor_id, RequestResponder respond) {
  const ExecutorSummary* summary = registry_.find(executor_id);
  if (summary == nullptr) {
    respond_text(respond, HttpStatus::NotFound, "unknown executor", "text/html; charset=utf-8");
    return;
  }
  const ExecutorProfile profile = profile_or_default(profiles_, executor_id);
  respond_text(respond, HttpStatus::Ok, render_executor_page(*summary, profile), "text/html; charset=utf-8");
}

void HttpFrontend::handle_executor_overview(std::string executor_id, RequestResponder respond) {
  const ExecutorSummary* summary = registry_.find(executor_id);
  if (summary == nullptr) {
    respond_text(respond, HttpStatus::NotFound, "unknown executor", "text/html; charset=utf-8");
    return;
  }
  struct OverviewState {
    ExecutorOverviewView view;
    std::int32_t pending = 4;
    RequestResponder respond;
  };
  auto state = dojio::SharedValue<OverviewState>::make(std::pmr::get_default_resource());
  state->view.summary = *summary;
  state->respond = std::move(respond);

  const auto finish = [state]() {
    state->pending -= 1;
    if (state->pending > 0) {
      return;
    }
    respond_text(state->respond, HttpStatus::Ok, render_executor_overview(state->view), "text/html; charset=utf-8");
  };
  const auto record_error = [state](const MhpcError& error) {
    if (state->view.error.empty()) {
      state->view.error = error_to_string(error);
    }
  };

  registry_.call(executor_id, "host.info", Json::object(), [state, finish, record_error](Result<Json> result) {
    if (!result) {
      record_error(result.error());
    } else {
      Result<HostInfo> host = host_info_from_json(*result);
      if (host) {
        state->view.host = *host;
        state->view.has_host_info = true;
      } else {
        record_error(host.error());
      }
    }
    finish();
  });
  registry_.call(executor_id, "slurm.list_partitions", Json::object(),
                 [state, finish, record_error](Result<Json> result) {
                   if (!result) {
                     record_error(result.error());
                   } else {
                     Result<std::vector<PartitionInfo>> partitions = partitions_from_json(*result);
                     if (partitions) {
                       state->view.partitions = std::move(*partitions);
                     } else {
                       record_error(partitions.error());
                     }
                   }
                   finish();
                 });
  registry_.call(executor_id, "slurm.list_nodes", Json::object(), [state, finish, record_error](Result<Json> result) {
    if (!result) {
      record_error(result.error());
    } else {
      Result<std::vector<NodeInfo>> nodes = nodes_from_json(*result);
      if (nodes) {
        state->view.nodes = std::move(*nodes);
      } else {
        record_error(nodes.error());
      }
    }
    finish();
  });
  registry_.call(executor_id, "slurm.list_jobs", Json::object(), [state, finish, record_error](Result<Json> result) {
    if (!result) {
      record_error(result.error());
    } else {
      Result<std::vector<JobInfo>> jobs = jobs_from_json(*result);
      if (jobs) {
        state->view.jobs = std::move(*jobs);
      } else {
        record_error(jobs.error());
      }
    }
    finish();
  });
}

void HttpFrontend::handle_mcp_token_create(const Request& request, RequestResponder respond) {
  const FormFields fields = parse_form(std::string_view{request.body.data(), request.body.size()});
  const bool all_executors = !form_value(fields, "all_executors").empty();
  Result<McpTokenRecord> created =
      tokens_.create(form_value(fields, "label"), form_values(fields, "executor_id"), all_executors);

  TokenPageView view{};
  view.tokens = tokens_.records();
  view.executors = registry_.summaries();
  if (!created) {
    view.error = error_to_string(created.error());
  } else {
    view.created_secret = created->secret;
    view.created_label = created->label;
    log_info("MCP token '{}' created for {} executor(s)", created->label,
             created->all_executors ? std::string{"all"} : std::to_string(created->executor_ids.size()));
  }
  respond_text(respond, HttpStatus::Ok, render_token_list(view), "text/html; charset=utf-8");
}

void HttpFrontend::handle_mcp_token_revoke(std::string token_id, RequestResponder respond) {
  TokenPageView view{};
  if (!tokens_.revoke(token_id)) {
    view.error = "unknown MCP token";
  } else {
    log_info("MCP token {} revoked", token_id);
  }
  view.tokens = tokens_.records();
  view.executors = registry_.summaries();
  respond_text(respond, HttpStatus::Ok, render_token_list(view), "text/html; charset=utf-8");
}

void HttpFrontend::handle_executor_profile(const Request& request, std::string executor_id, RequestResponder respond) {
  const FormFields fields = parse_form(std::string_view{request.body.data(), request.body.size()});
  ExecutorProfile profile = profile_or_default(profiles_, executor_id);
  profile.name = form_value(fields, "name");
  profile.description = form_value(fields, "description");
  profile.partition = form_value(fields, "partition");
  profile.account = form_value(fields, "account");
  profile.qos = form_value(fields, "qos");

  ExecutorProfileView view{};
  view.executor_id = executor_id;
  Result<std::vector<std::string>> prefixes = split_workdir_prefixes(form_value(fields, "workdir_prefixes"));
  if (!prefixes) {
    view.profile = profile;
    view.status = "error: " + error_to_string(prefixes.error());
  } else {
    profile.workdir_prefixes = std::move(*prefixes);
    profiles_.set(executor_id, profile);
    view.profile = std::move(profile);
    view.status = "saved";
    log_info("executor {} profile updated", executor_id);
  }
  respond_text(respond, HttpStatus::Ok, render_profile_form(view), "text/html; charset=utf-8");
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
      const FormFields fields = parse_form(std::string_view{request.body.data(), request.body.size()});
      if (token_equals(form_value(fields, "token"), options_.gui_token)) {
        Response out = Response::make(HttpStatus::SeeOther, "", "text/html");
        out.headers.set("Location", "/");
        out.headers.set("Set-Cookie", "mhpc_gui_session=" + options_.gui_token + "; HttpOnly; SameSite=Strict; Path=/");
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
    view.tc_address = tc_address_;
    view.executors = registry_.summaries();
    view.mcp_token_count = tokens_.size();
    respond_text(respond, HttpStatus::Ok, render_main_page(view), "text/html; charset=utf-8");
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
  if (path == "/ui/mcp-tokens" && method == "GET") {
    TokenPageView view{};
    view.tokens = tokens_.records();
    view.executors = registry_.summaries();
    respond_text(respond, HttpStatus::Ok, render_tokens_page(view), "text/html; charset=utf-8");
    return;
  }

  const std::vector<std::string> segments = path_segments(path);
  if (segments.size() == 2U && segments[0] == "ui" && segments[1] == "mcp-tokens") {
    TokenPageView view{};
    view.tokens = tokens_.records();
    view.executors = registry_.summaries();
    respond_text(respond, HttpStatus::Ok, render_tokens_page(view), "text/html; charset=utf-8");
    return;
  }
  if (segments.size() == 3U && segments[0] == "ui" && segments[1] == "mcp-tokens" && segments[2] == "create" &&
      method == "POST") {
    handle_mcp_token_create(request, std::move(respond));
    return;
  }
  if (segments.size() == 4U && segments[0] == "ui" && segments[1] == "mcp-tokens" && segments[3] == "revoke" &&
      method == "POST") {
    handle_mcp_token_revoke(segments[2], std::move(respond));
    return;
  }

  if (segments.size() >= 3U && segments[0] == "ui" && segments[1] == "executors") {
    const std::string& executor_id = segments[2];
    if (segments.size() == 4U && segments[3] == "disconnect" && method == "POST") {
      registry_.remove(executor_id);
      profiles_.remove(executor_id);
      log_info("executor {} disconnected by the operator", executor_id);
      Response out = Response::make(HttpStatus::SeeOther, "", "text/html");
      out.headers.set("Location", "/");
      respond(std::move(out));
      return;
    }
    if (segments.size() == 4U && segments[3] == "profile" && method == "POST") {
      handle_executor_profile(request, executor_id, std::move(respond));
      return;
    }
    if (segments.size() == 3U) {
      handle_executor_page(executor_id, std::move(respond));
      return;
    }
    if (segments.size() == 4U && segments[3] == "overview") {
      handle_executor_overview(executor_id, std::move(respond));
      return;
    }
    if (segments.size() == 4U && segments[3] == "files") {
      Json params = Json::object();
      const std::optional<std::string_view> requested = query_param(query, "path");
      params.set("path", Json::string(requested.has_value() ? std::string{*requested} : std::string{}));
      const std::string browser_executor = executor_id;
      registry_.call(executor_id, "fs.list", std::move(params),
                     [respond = std::move(respond), browser_executor](Result<Json> result) mutable {
                       if (!result) {
                         respond_text(respond, HttpStatus::InternalServerError, error_to_string(result.error()));
                         return;
                       }
                       Result<FileBrowserView> view = file_browser_from_json(browser_executor, *result);
                       if (!view) {
                         respond_text(respond, HttpStatus::InternalServerError, error_to_string(view.error()));
                         return;
                       }
                       respond_text(respond, HttpStatus::Ok, render_file_browser(*view), "text/html; charset=utf-8");
                     });
      return;
    }
    if (segments.size() == 4U && segments[3] == "sandbox") {
      if (method == "POST") {
        Json params = Json::object();
        const FormFields fields = parse_form(std::string_view{request.body.data(), request.body.size()});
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
      const std::string jobs_executor = executor_id;
      registry_.call(executor_id, "slurm.list_jobs", Json::object(),
                     [respond = std::move(respond), jobs_executor](Result<Json> result) mutable {
                       if (!result) {
                         respond_text(respond, HttpStatus::InternalServerError, error_to_string(result.error()));
                         return;
                       }
                       Result<std::vector<JobInfo>> jobs = jobs_from_json(*result);
                       if (!jobs) {
                         respond_text(respond, HttpStatus::InternalServerError, error_to_string(jobs.error()));
                         return;
                       }
                       JobsView view{};
                       view.executor_id = jobs_executor;
                       view.jobs = std::move(*jobs);
                       respond_text(respond, HttpStatus::Ok, render_jobs_fragment(view), "text/html; charset=utf-8");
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
