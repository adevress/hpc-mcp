#include <mhpc/web_gui.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fmt/format.h>

namespace mhpc {

namespace {

[[nodiscard]] std::string layout(std::string_view title, std::string_view body) {
  return fmt::format(
      "<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
      "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
      "<title>{}</title>\n"
      "<script src=\"/assets/htmx.min.js\"></script>\n"
      "<link rel=\"stylesheet\" href=\"/assets/style.css\">\n"
      "</head>\n<body>\n<header><a href=\"/\" class=\"brand\">mhpc</a>"
      "<a href=\"/logout\" class=\"logout\">logout</a></header>\n<main>\n{}\n</main>\n</body>\n</html>\n",
      html_escape(title), body);
}

[[nodiscard]] std::string badge(std::string_view label, bool ok) {
  return fmt::format("<span class=\"badge {}\">{}</span>", ok ? "ok" : "off", html_escape(label));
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
  std::string body = "<section class=\"card narrow\">\n<h1>mhpc</h1>\n"
                     "<p>Paste the WebGUI token printed by <code>mhpc serve</code>.</p>\n";
  if (!error.empty()) {
    body += fmt::format("<p class=\"error\">{}</p>\n", html_escape(error));
  }
  body += "<form method=\"post\" action=\"/login\">\n"
          "<input type=\"password\" name=\"token\" placeholder=\"WebGUI token\" autofocus>\n"
          "<button type=\"submit\">Sign in</button>\n</form>\n</section>";
  return layout("Login", body);
}

std::string render_dashboard_page(const DashboardView& view) {
  std::string body = "<section class=\"card\">\n<h1>mhpc server</h1>\n";
  body += fmt::format("<p>HTTP URL: <code>{}</code></p>\n", html_escape(view.http_url));
  body += "<h2>MCP token</h2>\n";
  body += fmt::format("<pre id=\"mcp-token\">{}</pre>\n", html_escape(view.mcp_token));
  body += "<button hx-post=\"/ui/mcp-token/rotate\" hx-target=\"#mcp-token\" hx-swap=\"outerHTML\">"
          "Rotate token</button>\n";
  body += "<h2>Connect an executor</h2>\n";
  if (view.tc_address.empty()) {
    body += "<p class=\"warn\">Waiting for the tailpeer tunnel to start...</p>\n";
  } else {
    body += fmt::format("<pre>mhpc executor --server {}</pre>\n", html_escape(view.tc_address));
  }
  body += "<h2>Connected executors</h2>\n";
  body += "<div id=\"executors\" hx-get=\"/ui/executors\" hx-trigger=\"load, every 3s\">";
  body += render_executor_table(view.executors);
  body += "</div>\n</section>";
  return layout("mhpc", body);
}

std::string render_executor_table(const std::vector<ExecutorSummary>& executors) {
  if (executors.empty()) {
    return "<p class=\"muted\">No executor connected.</p>";
  }
  std::string table = "<table><thead><tr><th>Name</th><th>Host</th><th>Slurm</th><th>bwrap</th><th></th></tr>"
                      "</thead><tbody>";
  for (const ExecutorSummary& executor : executors) {
    table += "<tr>";
    table += fmt::format("<td><a href=\"/ui/executors/{0}\">{1}</a></td>", html_escape(executor.executor_id),
                         html_escape(executor.name.empty() ? executor.executor_id : executor.name));
    table += fmt::format("<td>{}</td>", html_escape(executor.hostname));
    table += fmt::format("<td>{}</td>", badge(executor.slurm_version.empty() ? "n/a" : executor.slurm_version,
                                              executor.flag(ExecutorSummaryFlag::k_slurm_available)));
    table += fmt::format("<td>{}</td>", badge(executor.bwrap_version.empty() ? "n/a" : executor.bwrap_version,
                                              executor.flag(ExecutorSummaryFlag::k_bwrap_available)));
    table += fmt::format("<td><button hx-post=\"/ui/executors/{0}/disconnect\" hx-target=\"#executors\" "
                         "hx-confirm=\"Disconnect {1}?\">Disconnect</button></td>",
                         html_escape(executor.executor_id), html_escape(executor.name));
    table += "</tr>";
  }
  table += "</tbody></table>";
  return table;
}

std::string render_resources_fragment(const ResourcesView& view) {
  std::string body = "<nav class=\"tabs\">"
                     "<a hx-get=\"/ui/executors/" +
                     html_escape(view.executor_id) +
                     "/resources\" hx-target=\"#tab-panel\">Resources</a>"
                     "<a hx-get=\"/ui/executors/" +
                     html_escape(view.executor_id) +
                     "/files\" hx-target=\"#tab-panel\">Files</a>"
                     "<a hx-get=\"/ui/executors/" +
                     html_escape(view.executor_id) +
                     "/sandbox\" hx-target=\"#tab-panel\">Sandbox</a>"
                     "<a hx-get=\"/ui/executors/" +
                     html_escape(view.executor_id) + "/jobs\" hx-target=\"#tab-panel\">Jobs</a></nav>";
  body += "<h2>Partitions</h2><table><thead><tr><th>Name</th><th>State</th><th>Nodes</th><th>CPUs</th>"
          "<th>Time limit</th><th>GRES</th></tr></thead><tbody>";
  for (const PartitionInfo& partition : view.partitions) {
    body +=
        fmt::format("<tr><td>{}</td><td>{}</td><td>{}</td><td>{}/{}</td><td>{}</td><td>{}</td></tr>",
                    html_escape(partition.name), html_escape(partition.state), fmt::format("{}", partition.nodes_total),
                    fmt::format("{}", partition.cpus_allocated), fmt::format("{}", partition.cpus_total),
                    html_escape(partition.time_limit), html_escape(partition.gres));
  }
  body += "</tbody></table>";
  body += "<h2>Nodes</h2><table><thead><tr><th>Name</th><th>Partition</th><th>State</th><th>CPUs</th>"
          "<th>Memory</th><th>GRES</th></tr></thead><tbody>";
  for (const NodeInfo& node : view.nodes) {
    body += fmt::format("<tr><td><a hx-get=\"/ui/executors/{0}/nodes/{1}\" hx-target=\"#node-detail\">{1}</a></td>"
                        "<td>{2}</td><td>{3}</td><td>{4}/{5}</td><td>{6} MB</td><td>{7}</td></tr>",
                        html_escape(view.executor_id), html_escape(node.name), html_escape(node.partition),
                        html_escape(node.state), fmt::format("{}", node.cpus_allocated),
                        fmt::format("{}", node.cpus_total), fmt::format("{}", node.memory_mb), html_escape(node.gres));
  }
  body += "</tbody></table><div id=\"node-detail\"></div>";
  return body;
}

std::string render_node_detail(const NodeHardware& hardware) {
  std::string body = fmt::format("<div class=\"card\"><h3>{}</h3>", html_escape(hardware.node_name));
  body += fmt::format("<p>Arch: {} | OS: {} | State: {}</p>", html_escape(hardware.arch), html_escape(hardware.os),
                      html_escape(hardware.state));
  body += fmt::format("<p>Sockets: {} | Cores/socket: {} | Threads/core: {} | CPUs: {}/{} allocated</p>",
                      fmt::format("{}", hardware.sockets), fmt::format("{}", hardware.cores_per_socket),
                      fmt::format("{}", hardware.threads_per_core), fmt::format("{}", hardware.cpus_alloc),
                      fmt::format("{}", hardware.cpus_total));
  body += fmt::format("<p>Memory: {} MB total, {} MB free</p>", fmt::format("{}", hardware.memory_mb),
                      fmt::format("{}", hardware.free_mem_mb));
  body += "<p>GPUs: ";
  if (hardware.gpus.empty()) {
    body += "none";
  } else {
    for (const GpuSpec& gpu : hardware.gpus) {
      body += fmt::format("{}x {} ", html_escape(gpu.type), fmt::format("{}", gpu.count));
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
  body += "<table><thead><tr><th>Name</th><th>Type</th><th>Size</th><th>Mode</th></tr></thead><tbody>";
  for (const FileEntryView& entry : view.entries) {
    const std::string child = view.path == "/" ? "/" + entry.name : view.path + "/" + entry.name;
    if (entry.type == "dir") {
      body += fmt::format("<tr><td><a hx-get=\"/ui/executors/{0}/files?path={1}\" hx-target=\"#tab-panel\">{2}</a>"
                          "</td><td>dir</td><td></td><td>{3}</td></tr>",
                          html_escape(view.executor_id), html_escape(child), html_escape(entry.name),
                          html_escape(entry.mode_octal));
    } else {
      body += fmt::format("<tr><td><a href=\"/ui/executors/{0}/files/download?path={1}\">{2}</a></td><td>{3}</td>"
                          "<td>{4}</td><td>{5}</td></tr>",
                          html_escape(view.executor_id), html_escape(child), html_escape(entry.name),
                          html_escape(entry.type), fmt::format("{}", entry.size), html_escape(entry.mode_octal));
    }
  }
  body += "</tbody></table>";
  body += fmt::format("<form hx-post=\"/ui/executors/{0}/files/upload\" hx-encoding=\"multipart/form-data\" "
                      "hx-target=\"#tab-panel\">"
                      "<input type=\"hidden\" name=\"path\" value=\"{1}\">"
                      "<input type=\"file\" name=\"file\"><button type=\"submit\">Upload</button></form>",
                      html_escape(view.executor_id), html_escape(view.path));
  body += fmt::format("<form hx-post=\"/ui/executors/{0}/files/mkdir\" hx-target=\"#tab-panel\">"
                      "<input type=\"hidden\" name=\"path\" value=\"{1}\">"
                      "<input type=\"text\" name=\"name\" placeholder=\"new directory\">"
                      "<button type=\"submit\">mkdir</button></form>",
                      html_escape(view.executor_id), html_escape(view.path));
  return body;
}

std::string render_sandbox_row() {
  return "<tr class=\"mount-row\"><td><input type=\"text\" name=\"mount_path\" placeholder=\"/data\"></td>"
         "<td><select name=\"mount_mode\"><option value=\"ro\">ro</option><option value=\"rw\">rw</option>"
         "<option value=\"deny\">deny</option></select></td>"
         "<td><button type=\"button\" onclick=\"this.closest('tr').remove()\">remove</button></td></tr>";
}

std::string render_sandbox_editor(const SandboxEditorView& view) {
  std::string body = fmt::format("<h2>Sandbox: {}</h2>", html_escape(view.executor_id));
  if (!view.status.empty()) {
    body += fmt::format("<p class=\"{}\">{}</p>", view.status.rfind("error", 0U) == 0U ? "error" : "ok",
                        html_escape(view.status));
  }
  body += fmt::format("<form hx-post=\"/ui/executors/{0}/sandbox\" hx-target=\"#tab-panel\">"
                      "<label>Working directory <input type=\"text\" name=\"working_dir\" value=\"{1}\"></label><br>"
                      "<table id=\"mounts\"><thead><tr><th>Path</th><th>Mode</th><th></th></tr></thead><tbody>",
                      html_escape(view.executor_id), html_escape(view.policy.working_dir));
  for (const MountRule& mount : view.policy.mounts) {
    body += fmt::format("<tr class=\"mount-row\"><td><input type=\"text\" name=\"mount_path\" value=\"{}\"></td>"
                        "<td><select name=\"mount_mode\">"
                        "<option value=\"ro\"{}>ro</option><option value=\"rw\"{}>rw</option>"
                        "<option value=\"deny\"{}>deny</option></select></td>"
                        "<td><button type=\"button\" onclick=\"this.closest('tr').remove()\">remove</button></td></tr>",
                        html_escape(mount.path), mount.mode == MountMode::ReadOnly ? " selected" : "",
                        mount.mode == MountMode::ReadWrite ? " selected" : "",
                        mount.mode == MountMode::Deny ? " selected" : "");
  }
  body += "</tbody></table>";
  body += "<button type=\"button\" hx-get=\"/ui/sandbox-row\" hx-target=\"#mounts tbody\" hx-swap=\"beforeend\">"
          "Add mount</button><br>";
  body += fmt::format("<label><input type=\"checkbox\" name=\"network\"{}> allow network</label><br>",
                      view.policy.flag(SandboxFlag::k_allow_network) ? " checked" : "");
  for (const auto& [index, label] : {std::pair<std::uint64_t, const char*>{SandboxFlag::k_unshare_user, "unshare user"},
                                     {SandboxFlag::k_unshare_pid, "unshare pid"},
                                     {SandboxFlag::k_unshare_ipc, "unshare ipc"},
                                     {SandboxFlag::k_unshare_uts, "unshare uts"},
                                     {SandboxFlag::k_unshare_cgroup, "unshare cgroup"}}) {
    body += fmt::format("<label><input type=\"checkbox\" name=\"unshare_{}\"{}> {}</label><br>", label,
                        view.policy.flag(index) ? " checked" : "", label);
  }
  body += "<button type=\"submit\">Apply policy</button></form>";
  body += fmt::format("<h3>bwrap preview</h3><pre>{}</pre>", html_escape(view.bwrap_preview));
  return body;
}

std::string render_jobs_fragment(const JobsView& view) {
  std::string body = "<table><thead><tr><th>Job</th><th>Name</th><th>Partition</th><th>State</th><th>CPUs</th>"
                     "<th>Time</th><th>Logs</th></tr></thead><tbody>";
  for (const JobInfo& job : view.jobs) {
    body +=
        fmt::format("<tr><td>{0}</td><td>{1}</td><td>{2}</td><td>{3}</td><td>{4}</td><td>{5}</td>"
                    "<td><button hx-get=\"/ui/executors/{6}/jobs/{0}/logs?stream=stdout\" "
                    "hx-target=\"#job-log-panel\">stdout</button></td></tr>",
                    html_escape(job.job_id), html_escape(job.name), html_escape(job.partition), html_escape(job.state),
                    fmt::format("{}", job.cpus), html_escape(job.time_used), html_escape(view.executor_id));
  }
  body += "</tbody></table><div id=\"job-log-panel\"></div>";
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
