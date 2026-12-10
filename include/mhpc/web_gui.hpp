#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mhpc/access_control.hpp>
#include <mhpc/host_info.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <mhpc/sandbox.hpp>
#include <mhpc/slurm_types.hpp>

namespace mhpc {

/// Escapes text for HTML text/attribute contexts (XSS safe).
[[nodiscard]] std::string html_escape(std::string_view text);

struct FileEntryView {
  std::string name;
  std::string type;
  std::uint64_t size = 0;
  std::string mode_octal;
  std::int64_t mtime_sec = 0;
};

/// Main page: live executor list plus the MCP/tunnel connection helpers.
struct DashboardView {
  std::string http_url;
  std::string tc_address;
  std::vector<ExecutorSummary> executors;
  std::size_t mcp_token_count = 0;
};

/// Live overview fragment of one executor: host resources + full Slurm view.
struct ExecutorOverviewView {
  ExecutorSummary summary;
  bool has_host_info = false;
  HostInfo host;
  std::vector<PartitionInfo> partitions;
  std::vector<NodeInfo> nodes;
  std::vector<JobInfo> jobs;
  std::string error;
};

/// Operator profile editor of one executor.
struct ExecutorProfileView {
  std::string executor_id;
  ExecutorProfile profile;
  std::string status;
};

/// MCP access-token management page / fragment.
struct TokenPageView {
  std::vector<McpTokenRecord> tokens;
  std::vector<ExecutorSummary> executors;
  std::string created_secret;
  std::string created_label;
  std::string error;
};

struct FileBrowserView {
  std::string executor_id;
  std::string path;
  std::string parent;
  std::vector<FileEntryView> entries;
};

struct SandboxEditorView {
  std::string executor_id;
  SandboxPolicy policy;
  std::string bwrap_preview;
  std::string status;
};

struct JobsView {
  std::string executor_id;
  std::vector<JobInfo> jobs;
};

[[nodiscard]] std::string render_login_page(std::string_view error);
[[nodiscard]] std::string render_main_page(const DashboardView& view);

/// Executor cards with real-time connection status; each card links to the
/// executor detail page.
[[nodiscard]] std::string render_executor_table(const std::vector<ExecutorSummary>& executors);

/// Full executor detail page (system + Slurm overview, profile editor, tabs).
[[nodiscard]] std::string render_executor_page(const ExecutorSummary& summary, const ExecutorProfile& profile);
[[nodiscard]] std::string render_executor_overview(const ExecutorOverviewView& view);
[[nodiscard]] std::string render_profile_form(const ExecutorProfileView& view);

/// Token management page and its swappable list fragment.
[[nodiscard]] std::string render_tokens_page(const TokenPageView& view);
[[nodiscard]] std::string render_token_list(const TokenPageView& view);

[[nodiscard]] std::string render_node_detail(const NodeHardware& hardware);
[[nodiscard]] std::string render_file_browser(const FileBrowserView& view);
[[nodiscard]] std::string render_sandbox_editor(const SandboxEditorView& view);
[[nodiscard]] std::string render_sandbox_row();
[[nodiscard]] std::string render_jobs_fragment(const JobsView& view);
[[nodiscard]] std::string render_log_fragment(std::string_view job_id, std::string_view stream,
                                              std::string_view content);

/// The 3xx/401 helper used when no valid GUI session cookie is present.
[[nodiscard]] std::string render_redirect(std::string_view location);

} // namespace mhpc
