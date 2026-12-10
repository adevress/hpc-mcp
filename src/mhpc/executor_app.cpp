#include <mhpc/executor_app.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <unistd.h>
#include <utility>

#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <vector>

#include <dojio/ring_engine.hpp>
#include <fmt/format.h>
#include <mhpc/error.hpp>
#include <mhpc/host_info.hpp>
#include <mhpc/json.hpp>
#include <mhpc/log.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <mhpc/rpc_protocol.hpp>
#include <mhpc/rpc_session.hpp>
#include <mhpc/sandbox.hpp>
#include <mhpc/sandbox_fs.hpp>
#include <mhpc/slurm_client.hpp>
#include <mhpc/slurm_parser.hpp>
#include <mhpc/subprocess.hpp>
#include <tailpeer/addr.hpp>
#include <tailpeer/client.hpp>
#include <tailpeer/stream.hpp>

namespace mhpc {

namespace {

[[nodiscard]] std::string hostname() {
  char buffer[256] = {};
  if (::gethostname(buffer, sizeof(buffer)) == 0) {
    buffer[sizeof(buffer) - 1U] = '\0';
    return std::string{buffer};
  }
  return "unknown";
}

[[nodiscard]] Json fs_list_to_json(const FsListResult& result) {
  Json entries = Json::array();
  for (const FsEntry& entry : result.entries) {
    Json item = Json::object();
    item.set("name", Json::string(entry.name));
    item.set("type", Json::string(entry.type));
    item.set("size", Json::integer(static_cast<std::int64_t>(entry.size)));
    item.set("mode_octal", Json::string(entry.mode_octal));
    item.set("mtime_sec", Json::integer(entry.mtime_sec));
    entries.push_back(std::move(item));
  }
  Json out = Json::object();
  out.set("path", Json::string(result.path));
  out.set("entries", std::move(entries));
  return out;
}

[[nodiscard]] Json fs_read_to_json(const FsReadResult& result) {
  Json out = Json::object();
  out.set("path", Json::string(result.path));
  out.set("content", Json::string(result.content));
  out.set("bytes_returned", Json::integer(static_cast<std::int64_t>(result.content.size())));
  out.set("total_bytes", Json::integer(static_cast<std::int64_t>(result.total_bytes)));
  out.set("truncated", Json::boolean(result.truncated));
  out.set("next_offset", Json::integer(static_cast<std::int64_t>(result.next_offset)));
  return out;
}

[[nodiscard]] Json fs_write_to_json(const FsWriteResult& result) {
  Json out = Json::object();
  out.set("path", Json::string(result.path));
  out.set("bytes_written", Json::integer(static_cast<std::int64_t>(result.bytes_written)));
  return out;
}

/// Wraps a user batch script in a bwrap invocation (used by sandbox_wrap).
[[nodiscard]] Result<std::string> wrap_script_in_sandbox(const SandboxPolicy& policy, const std::string& bwrap_path,
                                                         const std::string& script) {
  const std::vector<std::string> command{"/bin/sh", "-c", script};
  Result<std::vector<std::string>> argv = build_bwrap_argv(policy, bwrap_path, command);
  if (!argv) {
    return argv.error();
  }
  std::string wrapper = "#!/bin/sh\n";
  wrapper += "exec";
  for (const std::string& element : *argv) {
    wrapper.push_back(' ');
    wrapper += shell_quote(element);
  }
  wrapper.push_back('\n');
  return wrapper;
}

/// Validates an optional submit path against the sandbox.
[[nodiscard]] Status validate_submit_path(const PathJail& jail, const Json& params, std::string_view key) {
  const std::string value{params.string_at(key).value_or("")};
  if (value.empty()) {
    return {};
  }
  Result<std::string> validated = jail.validate_write(value);
  if (!validated) {
    return validated.error();
  }
  return {};
}

/// Keeps only the last `lines` lines of a text blob (job-log tailing).
[[nodiscard]] std::string tail_lines(std::string_view text, std::int64_t lines) {
  if (lines <= 0) {
    return std::string{text};
  }
  std::size_t seen = 0;
  for (std::size_t index = text.size(); index > 0; index -= 1) {
    if (text[index - 1U] == '\n') {
      seen += 1;
      if (seen > static_cast<std::size_t>(lines)) {
        return std::string{text.substr(index)};
      }
    }
  }
  return std::string{text};
}

} // namespace

namespace {

/// One executor process: tunnel client, RPC dispatch, Slurm and sandbox.
class ExecutorApp {
public:
  ExecutorApp(dojio::RingEngine& ring, ExecutorRunOptions options)
      : ring_(ring), options_(std::move(options)), runner_(std::make_unique<AsyncSubprocessRunner>()),
        slurm_(std::make_unique<SlurmClient>(ring, *runner_)) {
    SandboxPolicy policy = SandboxPolicy::make_default(options_.workdir);
    Result<PathJail> jail = PathJail::create(policy);
    PathJail resolved = jail ? std::move(*jail) : PathJail{policy};
    fs_ = std::make_unique<SandboxFs>(ring, std::move(resolved));
  }

  Result<void> start() {
    tailpeer::Result<tailpeer::ConnInfo> parsed = tailpeer::parse_addr(options_.server_addr);
    if (!parsed) {
      return make_error(ErrorOpcode::InvalidArgument, "invalid server address: " + parsed.error().message);
    }
    tailpeer::ClientOptions client_options{};
    client_options.server = tailpeer::Addr{options_.server_addr};
    client_options.derp_map_url = options_.derp_map_url;
    tailpeer::Result<std::unique_ptr<tailpeer::Client>> created = tailpeer::Client::create(ring_, client_options);
    if (!created) {
      return make_error(ErrorOpcode::Disconnected, "tailpeer client creation failed: " + created.error().message);
    }
    client_ = std::move(*created);
    client_->dial_tcp_port(
        k_rpc_tunnel_port, [this](dojio::RingEngine& engine, tailpeer::Result<tailpeer::TcpStream> stream) {
          if (!stream) {
            log_error("could not dial the server tunnel port: {}", stream.error().message);
            return;
          }
          session_ = std::make_unique<RpcSession>(engine, std::make_unique<TailpeerRpcLink>(std::move(*stream)));
          session_->start([this](const RpcMessage& message) { handle_inbound(message); });
          slurm_->detect([this](dojio::RingEngine&, Result<SlurmEnvironment> environment) {
            if (environment) {
              SlurmEnvironment detected = *environment;
              detected.bwrap_available = detected.bwrap_available && !options_.bwrap_path.empty();
              slurm_->set_environment(std::move(detected));
            }
            send_hello();
          });
          log_info("connected to the mhpc server");
        });
    return {};
  }

private:
  void send_response(const RpcMessage& request, Result<Json> result) {
    if (session_ == nullptr) {
      return;
    }
    RpcMessage response{};
    response.kind = RpcKind::Response;
    response.id = request.id;
    if (result) {
      response.ok = true;
      response.result = *result;
    } else {
      response.ok = false;
      response.error = result.error();
    }
    session_->send(response);
  }

  void send_hello() {
    if (session_ == nullptr) {
      return;
    }
    log_debug("sending executor.hello to the server");
    const SlurmEnvironment& environment = slurm_->environment();
    Json params = Json::object();
    params.set("protocol_version", Json::integer(static_cast<std::int64_t>(k_rpc_protocol_version)));
    params.set("name", Json::string(options_.name.empty() ? hostname() : options_.name));
    const HostInfo host = collect_host_info();
    params.set("hostname", Json::string(host.hostname));
    params.set("username", Json::string(host.username));
    params.set("arch", Json::string(host.arch));
    params.set("os_name", Json::string(host.os_name));
    params.set("slurm_available", Json::boolean(environment.slurm_available));
    params.set("slurm_version", Json::string(environment.slurm_version));
    params.set("bwrap_available", Json::boolean(environment.bwrap_available));
    params.set("bwrap_version", Json::string(environment.bwrap_version));
    params.set("connected_since_ms", Json::integer(now_ms()));
    params.set("default_policy", sandbox_policy_to_json(fs_->jail().policy()));
    RpcMessage hello{};
    hello.kind = RpcKind::Notification;
    hello.method = "executor.hello";
    hello.params = std::move(params);
    session_->send(hello);
  }

  void handle_inbound(const RpcMessage& message) {
    if (message.kind != RpcKind::Request) {
      return;
    }
    const std::string& method = message.method;
    log_debug("executor received request {} (id {})", method, message.id);
    const Json& params = message.params;

    if (method == "slurm.list_partitions") {
      slurm_->list_partitions(
          [this, message](dojio::RingEngine&, Result<Json> result) { send_response(message, std::move(result)); });
      return;
    }
    if (method == "slurm.overview") {
      slurm_->overview(
          [this, message](dojio::RingEngine&, Result<Json> result) { send_response(message, std::move(result)); });
      return;
    }
    if (method == "slurm.list_nodes") {
      const Json copy = params;
      slurm_->list_nodes(copy, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "slurm.get_node_hardware") {
      const Json copy = params;
      slurm_->node_hardware(copy, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "slurm.submit_job") {
      const PathJail& jail = fs_->jail();
      for (const std::string_view key :
           {std::string_view{"working_dir"}, std::string_view{"output_path"}, std::string_view{"error_path"}}) {
        Status path_valid = validate_submit_path(jail, params, key);
        if (!path_valid) {
          send_response(message, path_valid.error());
          return;
        }
      }
      Json effective = params;
      if (effective.bool_at("sandbox_wrap").value_or(false)) {
        const std::string script{effective.string_at("script").value_or("")};
        Result<std::string> wrapper = wrap_script_in_sandbox(jail.policy(), options_.bwrap_path, script);
        if (!wrapper) {
          send_response(message, wrapper.error());
          return;
        }
        effective.set("script", Json::string(*wrapper));
        effective.set("sandbox_wrap", Json::boolean(false));
      }
      slurm_->submit_job(effective, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "slurm.list_jobs") {
      const Json copy = params;
      slurm_->list_jobs(copy, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "slurm.get_job") {
      const Json copy = params;
      slurm_->get_job(copy, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "sandbox.get_policy") {
      send_response(message, sandbox_policy_to_json(fs_->jail().policy()));
      return;
    }
    if (method == "sandbox.set_policy") {
      Result<SandboxPolicy> policy = sandbox_policy_from_json(params, fs_->jail().policy());
      if (!policy) {
        send_response(message, policy.error());
        return;
      }
      Result<PathJail> jail = PathJail::create(*policy);
      if (!jail) {
        send_response(message, jail.error());
        return;
      }
      fs_->set_jail(std::move(*jail));
      send_response(message, sandbox_policy_to_json(fs_->jail().policy()));
      return;
    }
    if (method == "fs.list") {
      const std::string path{params.string_at("path").value_or("")};
      fs_->list(path, [this, message](dojio::RingEngine&, Result<FsListResult> result) {
        send_response(message, result ? Result<Json>{fs_list_to_json(*result)} : Result<Json>{result.error()});
      });
      return;
    }
    if (method == "fs.read") {
      FsReadRequest request{};
      request.path = std::string{params.string_at("path").value_or("")};
      request.offset = static_cast<std::uint64_t>(params.int_at("offset_bytes").value_or(0));
      request.max_bytes = static_cast<std::uint64_t>(params.int_at("max_bytes").value_or(65536));
      request.max_bytes = std::min<std::uint64_t>(request.max_bytes, 1024U * 1024U);
      fs_->read(request, [this, message](dojio::RingEngine&, Result<FsReadResult> result) {
        send_response(message, result ? Result<Json>{fs_read_to_json(*result)} : Result<Json>{result.error()});
      });
      return;
    }
    if (method == "fs.write") {
      const std::string path{params.string_at("path").value_or("")};
      const std::string content{params.string_at("content").value_or("")};
      const bool create_parents = params.bool_at("create_parents").value_or(false);
      fs_->write(path, content, create_parents, [this, message](dojio::RingEngine&, Result<FsWriteResult> result) {
        send_response(message, result ? Result<Json>{fs_write_to_json(*result)} : Result<Json>{result.error()});
      });
      return;
    }
    if (method == "fs.mkdir") {
      const std::string path{params.string_at("path").value_or("")};
      fs_->mkdir(path, [this, message, path](dojio::RingEngine&, Result<void> result) {
        if (!result) {
          send_response(message, result.error());
          return;
        }
        Json out = Json::object();
        out.set("path", Json::string(path));
        send_response(message, std::move(out));
      });
      return;
    }
    if (method == "slurm.get_job_logs") {
      const std::string job_id{params.string_at("job_id").value_or("")};
      Status valid_id = validate_job_id(job_id);
      if (!valid_id) {
        send_response(message, valid_id.error());
        return;
      }
      const std::string stream{params.string_at("stream").value_or("stdout")};
      const Json request_params = params;
      Json job_params = Json::object();
      job_params.set("job_id", Json::string(job_id));
      slurm_->get_job(
          job_params, [this, message, request_params, stream, job_id](dojio::RingEngine&, Result<Json> job) {
            if (!job) {
              send_response(message, job.error());
              return;
            }
            const std::string_view field = stream == "stderr" ? "stderr_path" : "stdout_path";
            const std::string path{job->string_at(field).value_or("")};
            if (path.empty()) {
              send_response(message, make_error(ErrorOpcode::NotFound, "job has no log path"));
              return;
            }
            FsReadRequest request{};
            request.path = path;
            request.offset = static_cast<std::uint64_t>(request_params.int_at("offset_bytes").value_or(0));
            request.max_bytes = static_cast<std::uint64_t>(request_params.int_at("max_bytes").value_or(65536));
            request.max_bytes = std::min<std::uint64_t>(request.max_bytes, 1024U * 1024U);
            fs_->read(request, [this, message, stream, job_id, request_params](dojio::RingEngine&,
                                                                               Result<FsReadResult> read_result) {
              if (!read_result) {
                send_response(message, read_result.error());
                return;
              }
              Json out = fs_read_to_json(*read_result);
              const std::int64_t tail = request_params.int_at("tail_lines").value_or(0);
              if (tail > 0) {
                out.set("content", Json::string(tail_lines(read_result->content, tail)));
              }
              out.set("job_id", Json::string(job_id));
              out.set("stream", Json::string(stream));
              send_response(message, std::move(out));
            });
          });
      return;
    }
    if (method == "host.info") {
      send_response(message, host_info_to_json(collect_host_info()));
      return;
    }
    if (method == "slurm.cancel_job") {
      const Json copy = params;
      slurm_->cancel_job(copy, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "slurm.hold_job") {
      const Json copy = params;
      slurm_->hold_job(copy, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "slurm.release_job") {
      const Json copy = params;
      slurm_->release_job(copy, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "slurm.update_node") {
      const Json copy = params;
      slurm_->update_node(copy, [this, message](dojio::RingEngine&, Result<Json> result) {
        send_response(message, std::move(result));
      });
      return;
    }
    if (method == "executor.ping") {
      log_debug("executor answering executor.ping (id {})", message.id);
      Json result = Json::object();
      result.set("ts_ms", Json::integer(now_ms()));
      result.set("name", Json::string(options_.name.empty() ? hostname() : options_.name));
      result.set("slurm_available", Json::boolean(slurm_->environment().slurm_available));
      send_response(message, std::move(result));
      return;
    }
    send_response(message, make_error(ErrorOpcode::NotFound, "unknown executor method: " + method));
  }

  dojio::RingEngine& ring_;
  ExecutorRunOptions options_;
  std::unique_ptr<AsyncSubprocessRunner> runner_;
  std::unique_ptr<SlurmClient> slurm_;
  std::unique_ptr<SandboxFs> fs_;
  std::unique_ptr<tailpeer::Client> client_;
  std::unique_ptr<RpcSession> session_;
};

} // namespace

int run_executor(const ExecutorRunOptions& options) {
  if (options.server_addr.empty()) {
    log_error("missing --server <tc-address>");
    return 1;
  }
  auto engine_result = dojio::RingEngine::create();
  if (!engine_result) {
    log_error("could not create the dojio ring engine");
    return 1;
  }
  dojio::RingEngine& ring = **engine_result;
  ExecutorApp app(ring, options);
  Result<void> started = app.start();
  if (!started) {
    log_error("executor start failed: {}", error_to_string(started.error()));
    return 1;
  }
  ring.process(dojio::RingEngine::ProcessMode::Forever);
  return 0;
}

} // namespace mhpc
