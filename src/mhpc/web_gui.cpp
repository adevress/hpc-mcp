#include <mhpc/web_gui.hpp>

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fmt/format.h>

namespace mhpc {

namespace {

/// The bar's mark: a node at the centre of its links.
inline constexpr std::string_view k_crest_svg =
    "<svg class=\"bar-mark\" viewBox=\"0 0 16 16\" aria-hidden=\"true\">"
    "<path d=\"M8 1.5v4M8 10.5v4M1.5 8h4M10.5 8h4M3.4 3.4l2.6 2.6M10 10l2.6 2.6M12.6 3.4 10 6M6 10l-2.6 2.6\" "
    "fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.2\" stroke-linecap=\"round\"/>"
    "<rect x=\"6.5\" y=\"6.5\" width=\"3\" height=\"3\" fill=\"currentColor\"/></svg>";

/// What the sticky bar shows: an already-escaped middle slot, the current
/// section, and whether the page is a signed-in one.
struct BarOptions {
  std::string status;
  std::string active;
  std::string main_class;
  bool nav = true;
  bool logout = true;
};

[[nodiscard]] std::string layout(std::string_view title, std::string_view body, const BarOptions& bar = {}) {
  std::string header = "<header class=\"bar\">";
  header += "<a class=\"bar-brand\" href=\"/\" aria-label=\"mhpc, home\">";
  header += k_crest_svg;
  header += "<span>mhpc</span></a>";
  if (bar.nav) {
    header += "<nav class=\"bar-nav\" aria-label=\"Pages\">";
    header += fmt::format(
        "<a class=\"ws\" href=\"/\"{}><span class=\"ws-n\">1</span><span class=\"ws-l\">executors</span></a>",
        bar.active == "executors" ? " aria-current=\"page\"" : "");
    header += fmt::format(
        "<a class=\"ws\" href=\"/ui/mcp-tokens\"{}><span class=\"ws-n\">2</span><span class=\"ws-l\">tokens</span></a>",
        bar.active == "tokens" ? " aria-current=\"page\"" : "");
    header += "</nav>";
  }
  header += fmt::format("<p class=\"bar-status\">{}</p>", bar.status);
  if (bar.logout) {
    header += "<a class=\"bar-logout\" href=\"/logout\">logout</a>";
  }
  header += "</header>";

  std::string footer;
  if (bar.nav && bar.logout) {
    footer = "<footer class=\"foot\"><div class=\"foot-inner\"><p>mhpc &middot; MCP to Slurm</p>"
             "<p>WebGUI token printed by <code>mhpc serve</code></p></div></footer>";
  }
  return fmt::format("<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
                     "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
                     "<title>{}</title>\n<script src=\"/assets/htmx.min.js\"></script>\n"
                     "<link rel=\"stylesheet\" href=\"/assets/style.css\">\n</head>\n<body>\n{}\n"
                     "<main class=\"{}\">\n{}\n</main>\n{}\n</body>\n</html>\n",
                     html_escape(title), header, bar.main_class, body, footer);
}

[[nodiscard]] std::string tag(std::string_view label, std::string_view css) {
  return fmt::format("<span class=\"tag {}\">{}</span>", css, html_escape(label));
}

[[nodiscard]] std::string badge(std::string_view label, bool ok) { return tag(label, ok ? "tag-ok" : "tag-quiet"); }

[[nodiscard]] std::string status_badge(const ExecutorSummary& summary) {
  const ExecutorStatus status = executor_status(summary);
  const std::string_view name = executor_status_name(status);
  std::string_view css = "tag-warn";
  switch (status) {
  case ExecutorStatus::Connected:
    css = "tag-ok";
    break;
  case ExecutorStatus::Degraded:
    css = "tag-warn";
    break;
  case ExecutorStatus::Unreachable:
    css = "tag-bad";
    break;
  }
  return fmt::format("<span class=\"tag {}\" data-status=\"{}\">{}</span>", css, html_escape(name), html_escape(name));
}

/// Human readable executor label: the operator name, else a short peer key.
[[nodiscard]] std::string executor_label(const ExecutorSummary& summary) {
  if (!summary.name.empty()) {
    return summary.name;
  }
  if (summary.executor_id.size() <= 12U) {
    return summary.executor_id;
  }
  return summary.executor_id.substr(0, 12U) + "...";
}

[[nodiscard]] std::string format_epoch_ms(std::int64_t epoch_ms) {
  if (epoch_ms <= 0) {
    return "never";
  }
  const std::time_t seconds = static_cast<std::time_t>(epoch_ms / 1000);
  std::tm tm_value{};
  ::gmtime_r(&seconds, &tm_value);
  char buffer[32] = {};
  if (::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S UTC", &tm_value) == 0) {
    return "unknown";
  }
  return std::string{buffer};
}

[[nodiscard]] std::string format_duration(std::uint64_t seconds) {
  const std::uint64_t days = seconds / 86400U;
  const std::uint64_t hours = (seconds % 86400U) / 3600U;
  const std::uint64_t minutes = (seconds % 3600U) / 60U;
  if (days > 0U) {
    return fmt::format("{}d {:02}h {:02}m", days, hours, minutes);
  }
  if (hours > 0U) {
    return fmt::format("{}h {:02}m", hours, minutes);
  }
  return fmt::format("{}m {:02}s", minutes, seconds % 60U);
}

[[nodiscard]] std::string format_load(double value) { return fmt::format("{:.2f}", value); }

[[nodiscard]] std::string profile_summary(const ExecutorProfile& profile) {
  if (profile.name.empty() && profile.description.empty()) {
    return "<span class=\"muted\">no profile configured</span>";
  }
  std::string text = html_escape(profile.name.empty() ? profile.description : profile.name);
  if (!profile.partition.empty()) {
    text += fmt::format(" <span class=\"muted\">partition {}</span>", html_escape(profile.partition));
  }
  if (!profile.workdir_prefixes.empty()) {
    text += fmt::format(" <span class=\"muted\">{} workdir prefix(es)</span>", profile.workdir_prefixes.size());
  }
  return text;
}

} // namespace

std::string html_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8U);
  for (const char raw : text) {
    switch (raw) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    case '\'':
      out += "&#39;";
      break;
    default:
      out.push_back(raw);
      break;
    }
  }
  return out;
}

std::string render_login_page(std::string_view error) {
  std::string body = "<section class=\"win focus narrow\">\n<p class=\"eyebrow\">mhpc server</p>\n<h1>mhpc</h1>\n"
                     "<p class=\"lead\">Paste the WebGUI token printed by <code>mhpc serve</code>.</p>\n";
  if (!error.empty()) {
    body += fmt::format("<p class=\"error\">{}</p>\n", html_escape(error));
  }
  body += "<form method=\"post\" action=\"/login\">\n"
          "<label class=\"field\">WebGUI token <input type=\"password\" name=\"token\" placeholder=\"token\" "
          "autofocus></label>\n"
          "<button class=\"button\" type=\"submit\">Sign in</button>\n</form>\n</section>";
  BarOptions bar{};
  bar.nav = false;
  bar.logout = false;
  bar.main_class = "center";
  return layout("Login", body, bar);
}

std::string render_main_page(const DashboardView& view) {
  std::string body =
      "<section class=\"win focus\">\n<p class=\"eyebrow\">local server &middot; WebGUI</p>\n<h1>mhpc</h1>\n";
  body +=
      fmt::format("<p class=\"lead\">One HTTP port serves the MCP endpoint and this WebGUI, on <code>{}</code>.</p>\n",
                  html_escape(view.http_url));
  body += "<h2>Agent access</h2>\n";
  if (view.mcp_token_count == 0U) {
    body += "<p class=\"warn\">No MCP token configured: the <code>/mcp</code> endpoint stays closed until "
            "you create one.</p>\n";
  } else {
    body += fmt::format("<p><strong>{} MCP access token(s)</strong> configured.</p>\n", view.mcp_token_count);
  }
  body += "<p class=\"cta\"><a class=\"button\" href=\"/ui/mcp-tokens\">Manage MCP tokens</a>"
          "<a href=\"/ui/mcp-tokens\">Profiles and workdir prefixes</a></p>\n";
  body += "<h2>Connect an executor</h2>\n";
  if (view.tc_address.empty()) {
    body += "<p class=\"warn\">Waiting for the tailpeer tunnel to start...</p>\n";
  } else {
    body += fmt::format("<pre>mhpc executor --server {} --verbose</pre>\n", html_escape(view.tc_address));
  }
  body += "</section>\n";
  body += "<section class=\"win\">\n<p class=\"eyebrow\">cluster</p>\n<h2>Connected executors</h2>\n";
  body += "<div id=\"executors\" class=\"grid\" hx-get=\"/ui/executors\" hx-trigger=\"load, every 2s\">";
  body += render_executor_table(view.executors);
  body += "</div>\n</section>";

  BarOptions bar{};
  bar.active = "executors";
  bar.status = fmt::format("<code>{}</code>", html_escape(view.http_url));
  return layout("mhpc", body, bar);
}

std::string render_executor_table(const std::vector<ExecutorSummary>& executors) {
  if (executors.empty()) {
    return "<p class=\"muted\">No executor connected.</p>";
  }
  std::string cards;
  for (const ExecutorSummary& executor : executors) {
    const std::string status = std::string{executor_status_name(executor_status(executor))};
    cards += fmt::format("<a class=\"win executor status-{}\" href=\"/ui/executors/{}\">", status,
                         html_escape(executor.executor_id));
    cards += fmt::format("<h3><span class=\"exec-name\">{}</span>{}</h3>", html_escape(executor_label(executor)),
                         status_badge(executor));
    cards += fmt::format("<p class=\"exec-sub\">{}@{}</p>",
                         html_escape(executor.username.empty() ? "unknown" : executor.username),
                         html_escape(executor.hostname.empty() ? executor.executor_id : executor.hostname));
    cards += fmt::format("<p class=\"exec-tags\">{}{}{}</p>",
                         tag(executor.arch.empty() ? "arch n/a" : executor.arch, "tag-quiet"),
                         badge(executor.slurm_version.empty() ? "slurm n/a" : "slurm " + executor.slurm_version,
                               executor.flag(ExecutorSummaryFlag::k_slurm_available)),
                         badge(executor.bwrap_version.empty() ? "bwrap n/a" : "bwrap",
                               executor.flag(ExecutorSummaryFlag::k_bwrap_available)));
    cards +=
        fmt::format("<p class=\"exec-ping\">last pong: {}{}</p>", html_escape(format_epoch_ms(executor.last_pong_ms)),
                    executor.ping_rtt_ms >= 0 ? fmt::format(" ({} ms)", executor.ping_rtt_ms) : std::string{});
    if (executor.missed_pings > 0U) {
      cards += fmt::format("<p class=\"warn\">{} missed ping(s)</p>", executor.missed_pings);
    }
    cards += "</a>\n";
  }
  return cards;
}

std::string render_executor_page(const ExecutorSummary& summary, const ExecutorProfile& profile) {
  const std::string executor_id = html_escape(summary.executor_id);
  const std::string label = html_escape(executor_label(summary));
  std::string body = "<section class=\"win focus\">\n";
  body += "<p class=\"meta\"><a href=\"/\">&larr; all executors</a></p>\n<p class=\"eyebrow\">executor</p>\n";
  body += fmt::format("<h1>{}</h1>\n", label);
  body +=
      fmt::format("<p>{} <span class=\"muted\">id</span> <code>{}</code></p>\n", status_badge(summary), executor_id);
  body += fmt::format(
      "<p class=\"meta\">connected since {} &middot; last pong {}{}</p>\n",
      html_escape(format_epoch_ms(summary.connected_since_ms)), html_escape(format_epoch_ms(summary.last_pong_ms)),
      summary.ping_rtt_ms >= 0 ? fmt::format(" &middot; rtt {} ms", summary.ping_rtt_ms) : std::string{});
  body += fmt::format("<div class=\"cta\"><form method=\"post\" action=\"/ui/executors/{}/disconnect\">"
                      "<button class=\"button ghost\" type=\"submit\" onclick=\"return confirm('Disconnect this "
                      "executor?')\">Disconnect</button></form></div>\n",
                      executor_id);
  body += "</section>\n";
  body += fmt::format("<section class=\"win\" id=\"overview\" hx-get=\"/ui/executors/{}/overview\" "
                      "hx-trigger=\"load, every 10s\" hx-swap=\"innerHTML\">\n"
                      "<p class=\"muted\">Loading the live executor view...</p>\n</section>\n",
                      executor_id);
  body += "<section class=\"win\">\n<p class=\"eyebrow\">placement</p>\n<h2>Executor profile</h2>\n";
  body += "<div id=\"profile\">";
  ExecutorProfileView profile_view{};
  profile_view.executor_id = summary.executor_id;
  profile_view.profile = profile;
  body += render_profile_form(profile_view);
  body += "</div>\n</section>\n";
  body += "<section class=\"win\">\n<nav class=\"tabs\">";
  body += fmt::format("<a hx-get=\"/ui/executors/{}/files\" hx-target=\"#tab-panel\">Files</a>", executor_id);
  body += fmt::format("<a hx-get=\"/ui/executors/{}/sandbox\" hx-target=\"#tab-panel\">Sandbox</a>", executor_id);
  body += fmt::format("<a hx-get=\"/ui/executors/{}/jobs\" hx-target=\"#tab-panel\">Jobs</a>", executor_id);
  body += "</nav>\n<div id=\"tab-panel\"></div>\n</section>\n";

  BarOptions bar{};
  bar.active = "executors";
  bar.status = fmt::format("executor <strong>{}</strong>", label);
  return layout(executor_label(summary), body, bar);
}

std::string render_executor_overview(const ExecutorOverviewView& view) {
  std::string body;
  if (!view.error.empty()) {
    body += fmt::format("<p class=\"error\">{}</p>\n", html_escape(view.error));
  }
  body += "<p class=\"eyebrow\">system</p>\n<h2>System</h2>\n";
  if (!view.has_host_info) {
    body += "<p class=\"muted\">Host information unavailable.</p>\n";
  } else {
    const HostInfo& host = view.host;
    body += "<table class=\"keys\"><tbody>";
    body += fmt::format("<tr><th>Hostname</th><td>{}</td></tr>", html_escape(host.hostname));
    body += fmt::format("<tr><th>User</th><td>{}</td></tr>", html_escape(host.username));
    body += fmt::format("<tr><th>Architecture</th><td>{}</td></tr>", html_escape(host.arch));
    body += fmt::format("<tr><th>OS</th><td>{} ({})</td></tr>", html_escape(host.os_name), html_escape(host.kernel));
    body += fmt::format("<tr><th>CPU</th><td>{} &middot; {} cores / {} threads</td></tr>",
                        html_escape(host.cpu_model.empty() ? "unknown model" : host.cpu_model), host.cpu_cores,
                        host.cpu_threads);
    body += fmt::format("<tr><th>Load (1/5/15)</th><td>{} / {} / {}</td></tr>", format_load(host.load_1),
                        format_load(host.load_5), format_load(host.load_15));
    body += fmt::format("<tr><th>Processes</th><td>{} running / {} total</td></tr>", host.running_processes,
                        host.total_processes);
    body += fmt::format("<tr><th>Memory</th><td>{} MB total &middot; {} MB available &middot; {} MB free</td></tr>",
                        host.memory_total_mb, host.memory_available_mb, host.memory_free_mb);
    body += fmt::format("<tr><th>Swap</th><td>{} MB free of {} MB</td></tr>", host.swap_free_mb, host.swap_total_mb);
    body += fmt::format("<tr><th>Uptime</th><td>{}</td></tr>", format_duration(host.uptime_sec));
    body += "</tbody></table>\n";
  }

  body += "<p class=\"eyebrow\">slurm</p>\n<h2>Partitions</h2>\n";
  if (view.partitions.empty()) {
    body += "<p class=\"muted\">No partition reported.</p>\n";
  } else {
    body += "<table class=\"data\"><thead><tr><th>Name</th><th>State</th><th>Nodes</th><th>CPUs</th>"
            "<th>Time limit</th><th>GRES</th></tr></thead><tbody>";
    for (const PartitionInfo& partition : view.partitions) {
      body += fmt::format(
          "<tr><td>{0}{1}</td><td>{2}</td><td>{3}/{4}</td><td>{5}/{6}</td><td>{7}</td><td>{8}</td></tr>",
          html_escape(partition.name), partition.is_default ? " (default)" : "", html_escape(partition.state),
          partition.nodes_allocated, partition.nodes_total, partition.cpus_allocated, partition.cpus_total,
          html_escape(partition.time_limit), html_escape(partition.gres));
    }
    body += "</tbody></table>\n";
  }

  body += "<h2>Nodes</h2>\n";
  if (view.nodes.empty()) {
    body += "<p class=\"muted\">No node reported.</p>\n";
  } else {
    body += "<table class=\"data\"><thead><tr><th>Name</th><th>Partition</th><th>State</th><th>CPUs</th>"
            "<th>Memory</th><th>GRES</th></tr></thead><tbody>";
    for (const NodeInfo& node : view.nodes) {
      body += fmt::format("<tr><td><a hx-get=\"/ui/executors/{0}/nodes/{1}\" hx-target=\"#node-detail\">{1}</a></td>"
                          "<td>{2}</td><td>{3}</td><td>{4}/{5}</td><td>{6} MB</td><td>{7}</td></tr>",
                          html_escape(view.summary.executor_id), html_escape(node.name), html_escape(node.partition),
                          html_escape(node.state), node.cpus_allocated, node.cpus_total, node.memory_mb,
                          html_escape(node.gres));
    }
    body += "</tbody></table><div id=\"node-detail\"></div>\n";
  }

  body += "<h2>Jobs</h2>\n";
  if (view.jobs.empty()) {
    body += "<p class=\"muted\">No active job.</p>\n";
  } else {
    body += "<table class=\"data\"><thead><tr><th>Job</th><th>Name</th><th>Partition</th><th>State</th><th>CPUs</th>"
            "<th>Time</th></tr></thead><tbody>";
    for (const JobInfo& job : view.jobs) {
      body += fmt::format("<tr><td>{}</td><td>{}</td><td>{}</td><td>{}</td><td>{}</td><td>{}</td></tr>",
                          html_escape(job.job_id), html_escape(job.name), html_escape(job.partition),
                          html_escape(job.state), job.cpus, html_escape(job.time_used));
    }
    body += "</tbody></table>\n";
  }
  return body;
}

std::string render_profile_form(const ExecutorProfileView& view) {
  std::string body;
  if (!view.status.empty()) {
    body += fmt::format("<p class=\"{}\">{}</p>\n", view.status.rfind("error", 0U) == 0U ? "error" : "ok",
                        html_escape(view.status));
  }
  body += fmt::format("<p class=\"muted\">Current profile: {}</p>\n", profile_summary(view.profile));
  body +=
      fmt::format("<form hx-post=\"/ui/executors/{}/profile\" hx-target=\"#profile\">", html_escape(view.executor_id));
  body += "<div class=\"row\">";
  body += fmt::format("<label class=\"field\">Profile name<input type=\"text\" name=\"name\" value=\"{}\"></label>",
                      html_escape(view.profile.name));
  body +=
      fmt::format("<label class=\"field\">Description<input type=\"text\" name=\"description\" value=\"{}\"></label>",
                  html_escape(view.profile.description));
  body += "</div>\n<div class=\"row\">";
  body += fmt::format(
      "<label class=\"field\">Default partition<input type=\"text\" name=\"partition\" value=\"{}\"></label>",
      html_escape(view.profile.partition));
  body +=
      fmt::format("<label class=\"field\">Default account<input type=\"text\" name=\"account\" value=\"{}\"></label>",
                  html_escape(view.profile.account));
  body += fmt::format("<label class=\"field\">Default QOS<input type=\"text\" name=\"qos\" value=\"{}\"></label>",
                      html_escape(view.profile.qos));
  body += "</div>\n";
  std::string prefixes;
  for (const std::string& prefix : view.profile.workdir_prefixes) {
    prefixes += prefix;
    prefixes.push_back('\n');
  }
  body += fmt::format("<label class=\"field\">Workdir prefixes (one per line, absolute)"
                      "<textarea name=\"workdir_prefixes\" rows=\"4\">{}</textarea></label>",
                      html_escape(prefixes));
  body += "<button class=\"button\" type=\"submit\">Save profile</button></form>";
  return body;
}

std::string render_token_list(const TokenPageView& view) {
  std::string body;
  if (!view.error.empty()) {
    body += fmt::format("<p class=\"error\">{}</p>\n", html_escape(view.error));
  }
  if (!view.created_secret.empty()) {
    body += "<div class=\"win raised\">";
    body += fmt::format("<p class=\"eyebrow\">new token</p><p>New MCP token for <strong>{}</strong> "
                        "(copy it now, it is never shown again):</p>",
                        html_escape(view.created_label));
    body += fmt::format("<pre id=\"created-token\">{}</pre>\n", html_escape(view.created_secret));
    body += "</div>\n";
  }
  if (view.tokens.empty()) {
    body += "<p class=\"muted\">No MCP token exists: the <code>/mcp</code> endpoint rejects every request.</p>\n";
    return body;
  }
  body += "<table class=\"data\"><thead><tr><th>Label</th><th>Token</th><th>Executors</th><th>Created</th>"
          "<th></th></tr></thead><tbody>";
  for (const McpTokenRecord& token : view.tokens) {
    std::string scope = "all executors";
    if (!token.all_executors) {
      scope.clear();
      for (const std::string& executor_id : token.executor_ids) {
        if (!scope.empty()) {
          scope += ", ";
        }
        scope += executor_id.size() <= 12U ? executor_id : executor_id.substr(0, 12U) + "...";
      }
    }
    body += fmt::format("<tr><td>{}</td><td><code>{}</code></td><td>{}</td><td class=\"muted\">{}</td>"
                        "<td><button class=\"button ghost\" hx-post=\"/ui/mcp-tokens/{}/revoke\" "
                        "hx-target=\"#token-list\" hx-confirm=\"Revoke this token?\">Revoke</button></td></tr>",
                        html_escape(token.label), html_escape(token.fingerprint()), html_escape(scope),
                        html_escape(format_epoch_ms(token.created_ms)), html_escape(token.id));
  }
  body += "</tbody></table>";
  return body;
}

std::string render_tokens_page(const TokenPageView& view) {
  std::string body =
      "<section class=\"win focus\">\n<p class=\"eyebrow\">access control</p>\n<h1>MCP access tokens</h1>\n"
      "<p class=\"lead\">Each token authorizes one MCP client on the executors you select. No token exists "
      "until you create one.</p>\n";
  body += "<div id=\"token-list\">";
  body += render_token_list(view);
  body += "</div>\n</section>\n";
  body += "<section class=\"win\">\n<p class=\"eyebrow\">create</p>\n<h2>Create a token</h2>\n";
  body += "<form hx-post=\"/ui/mcp-tokens/create\" hx-target=\"#token-list\">";
  body += "<label class=\"field\">Label<input type=\"text\" name=\"label\" placeholder=\"agent-a\"></label>";
  body += "<fieldset><legend>Executors</legend>";
  body += "<label class=\"check\"><input type=\"checkbox\" name=\"all_executors\" value=\"1\"> all executors "
          "(including future ones)</label>";
  if (view.executors.empty()) {
    body += "<p class=\"muted\">No executor is connected yet: create an all-executors token or wait for one.</p>";
  }
  for (const ExecutorSummary& executor : view.executors) {
    body += fmt::format("<label class=\"check\"><input type=\"checkbox\" name=\"executor_id\" value=\"{}\"> {}</label>",
                        html_escape(executor.executor_id), html_escape(executor_label(executor)));
  }
  body += "</fieldset>";
  body += "<button class=\"button\" type=\"submit\">Create token</button></form>\n</section>\n";
  body += "<section class=\"win\">\n<h2>Executor profiles</h2>\n"
          "<p>Open an executor from the <a href=\"/\">main page</a> to associate its profile and "
          "workdir prefixes.</p>\n</section>";

  BarOptions bar{};
  bar.active = "tokens";
  return layout("MCP tokens", body, bar);
}

std::string render_node_detail(const NodeHardware& hardware) {
  std::string body = fmt::format("<div class=\"win\"><h3>{}</h3>", html_escape(hardware.node_name));
  body += fmt::format("<p class=\"meta\">arch {} &middot; os {} &middot; state {}</p>", html_escape(hardware.arch),
                      html_escape(hardware.os), html_escape(hardware.state));
  body += fmt::format("<p class=\"meta\">sockets {} &middot; cores/socket {} &middot; threads/core {} &middot; "
                      "cpus {}/{} allocated</p>",
                      hardware.sockets, hardware.cores_per_socket, hardware.threads_per_core, hardware.cpus_alloc,
                      hardware.cpus_total);
  body += fmt::format("<p class=\"meta\">memory {} MB total, {} MB free</p>", hardware.memory_mb, hardware.free_mem_mb);
  body += "<p>GPUs: ";
  if (hardware.gpus.empty()) {
    body += "none";
  } else {
    for (const GpuSpec& gpu : hardware.gpus) {
      body += fmt::format("{}x {} ", gpu.count, html_escape(gpu.type));
    }
  }
  body += "</p><p>NICs: ";
  for (const std::string& nic : hardware.nics) {
    body += fmt::format("{}, ", html_escape(nic));
  }
  body += "</p></div>";
  return body;
}

std::string render_file_browser(const FileBrowserView& view) {
  std::string body = fmt::format("<h2>Files: {}</h2>", html_escape(view.path));
  body += fmt::format("<p><a hx-get=\"/ui/executors/{0}/files?path={1}\" hx-target=\"#tab-panel\">..</a></p>",
                      html_escape(view.executor_id), html_escape(view.parent));
  body += "<table class=\"data\"><thead><tr><th>Name</th><th>Type</th><th>Size</th><th>Mode</th></tr></thead><tbody>";
  for (const FileEntryView& entry : view.entries) {
    const std::string child = view.path == "/" ? "/" + entry.name : view.path + "/" + entry.name;
    if (entry.type == "dir") {
      body += fmt::format("<tr><td><a hx-get=\"/ui/executors/{0}/files?path={1}\" hx-target=\"#tab-panel\">{2}</a>"
                          "</td><td>dir</td><td></td><td>{3}</td></tr>",
                          html_escape(view.executor_id), html_escape(child), html_escape(entry.name),
                          html_escape(entry.mode_octal));
    } else {
      body += fmt::format("<tr><td>{2}</td><td>{3}</td><td>{4}</td><td>{5}</td></tr>", html_escape(view.executor_id),
                          html_escape(child), html_escape(entry.name), html_escape(entry.type), entry.size,
                          html_escape(entry.mode_octal));
    }
  }
  body += "</tbody></table>";
  return body;
}

std::string render_sandbox_row() {
  return "<tr class=\"mount-row\"><td><input type=\"text\" name=\"mount_path\" placeholder=\"/data\"></td>"
         "<td><select name=\"mount_mode\"><option value=\"ro\">ro</option><option value=\"rw\">rw</option>"
         "<option value=\"deny\">deny</option></select></td>"
         "<td><button class=\"button ghost\" type=\"button\" onclick=\"this.closest('tr').remove()\">remove</button>"
         "</td></tr>";
}

std::string render_sandbox_editor(const SandboxEditorView& view) {
  std::string body = fmt::format("<h2>Sandbox: {}</h2>", html_escape(view.executor_id));
  if (!view.status.empty()) {
    body += fmt::format("<p class=\"{}\">{}</p>", view.status.rfind("error", 0U) == 0U ? "error" : "ok",
                        html_escape(view.status));
  }
  body += fmt::format("<form hx-post=\"/ui/executors/{0}/sandbox\" hx-target=\"#tab-panel\">"
                      "<label class=\"field\">Working directory<input type=\"text\" name=\"working_dir\" value=\"{1}\">"
                      "</label>"
                      "<table id=\"mounts\" class=\"data\"><thead><tr><th>Path</th><th>Mode</th><th></th></tr></thead>"
                      "<tbody>",
                      html_escape(view.executor_id), html_escape(view.policy.working_dir));
  for (const MountRule& mount : view.policy.mounts) {
    body += fmt::format("<tr class=\"mount-row\"><td><input type=\"text\" name=\"mount_path\" value=\"{}\"></td>"
                        "<td><select name=\"mount_mode\">"
                        "<option value=\"ro\"{}>ro</option><option value=\"rw\"{}>rw</option>"
                        "<option value=\"deny\"{}>deny</option></select></td>"
                        "<td><button class=\"button ghost\" type=\"button\" "
                        "onclick=\"this.closest('tr').remove()\">remove</button></td></tr>",
                        html_escape(mount.path), mount.mode == MountMode::ReadOnly ? " selected" : "",
                        mount.mode == MountMode::ReadWrite ? " selected" : "",
                        mount.mode == MountMode::Deny ? " selected" : "");
  }
  body += "</tbody></table>";
  body += "<p class=\"cta\"><button class=\"button ghost\" type=\"button\" hx-get=\"/ui/sandbox-row\" "
          "hx-target=\"#mounts tbody\" hx-swap=\"beforeend\">Add mount</button></p>";
  body += fmt::format("<label class=\"check\"><input type=\"checkbox\" name=\"network\"{}> allow network</label>",
                      view.policy.flag(SandboxFlag::k_allow_network) ? " checked" : "");
  for (const auto& [index, label] : {std::pair<std::uint64_t, const char*>{SandboxFlag::k_unshare_user, "unshare user"},
                                     {SandboxFlag::k_unshare_pid, "unshare pid"},
                                     {SandboxFlag::k_unshare_ipc, "unshare ipc"},
                                     {SandboxFlag::k_unshare_uts, "unshare uts"},
                                     {SandboxFlag::k_unshare_cgroup, "unshare cgroup"}}) {
    body += fmt::format("<label class=\"check\"><input type=\"checkbox\" name=\"unshare_{}\"{}> {}</label>", label,
                        view.policy.flag(index) ? " checked" : "", label);
  }
  body += "<p class=\"cta\"><button class=\"button\" type=\"submit\">Apply policy</button></p></form>";
  body += fmt::format("<p class=\"eyebrow\">bwrap preview</p><pre>{}</pre>", html_escape(view.bwrap_preview));
  return body;
}

std::string render_jobs_fragment(const JobsView& view) {
  std::string body = "<table class=\"data\"><thead><tr><th>Job</th><th>Name</th><th>Partition</th><th>State</th>"
                     "<th>CPUs</th><th>Time</th></tr></thead><tbody>";
  for (const JobInfo& job : view.jobs) {
    body += fmt::format("<tr><td>{}</td><td>{}</td><td>{}</td><td>{}</td><td>{}</td><td>{}</td></tr>",
                        html_escape(job.job_id), html_escape(job.name), html_escape(job.partition),
                        html_escape(job.state), job.cpus, html_escape(job.time_used));
  }
  body += "</tbody></table>";
  return body;
}

std::string render_log_fragment(std::string_view job_id, std::string_view stream, std::string_view content) {
  return fmt::format("<h3>{} {}</h3><pre>{}</pre>", html_escape(job_id), html_escape(stream), html_escape(content));
}

std::string render_redirect(std::string_view location) {
  return fmt::format("<!doctype html><html><head><meta http-equiv=\"refresh\" content=\"0; url={0}\"></head>"
                     "<body>Redirecting to <a href=\"{0}\">{0}</a>.</body></html>",
                     html_escape(location));
}

} // namespace mhpc
