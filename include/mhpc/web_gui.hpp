#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

struct DashboardView {
  std::string http_url;
  std::string mcp_token;
  std::string tc_address;
  std::vector<ExecutorSummary> executors;
};

struct ResourcesView {
  std::string executor_id;
  std::vector<PartitionInfo> partitions;
  std::vector<NodeInfo> nodes;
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
[[nodiscard]] std::string render_dashboard_page(const DashboardView& view);
[[nodiscard]] std::string render_executor_table(const std::vector<ExecutorSummary>& executors);
[[nodiscard]] std::string render_resources_fragment(const ResourcesView& view);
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
