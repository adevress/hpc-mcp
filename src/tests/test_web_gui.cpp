#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <mhpc/access_control.hpp>
#include <mhpc/mcp_protocol.hpp>
#include <mhpc/web_gui.hpp>

TEST_CASE("html escaping neutralizes markup") {
  CHECK(mhpc::html_escape("<script>alert('x')</script>") == "&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt;");
  CHECK(mhpc::html_escape("a & b") == "a &amp; b");
}

TEST_CASE("login page renders the form") {
  const std::string page = mhpc::render_login_page("");
  CHECK(page.find("action=\"/login\"") != std::string::npos);
  CHECK(page.find("htmx.min.js") != std::string::npos);
}

TEST_CASE("main page shows the token state and the executor list") {
  mhpc::DashboardView view{};
  view.http_url = "http://127.0.0.1:8080";
  view.tc_address = "tcABCD";
  view.mcp_token_count = 0U;

  const std::string closed = mhpc::render_main_page(view);
  CHECK(closed.find("No MCP token configured") != std::string::npos);
  CHECK(closed.find("/ui/mcp-tokens") != std::string::npos);
  CHECK(closed.find("tcABCD") != std::string::npos);
  CHECK(closed.find("hx-trigger=\"load, every 2s\"") != std::string::npos);

  view.mcp_token_count = 2U;
  mhpc::ExecutorSummary executor{};
  executor.executor_id = "exec-1";
  executor.name = "clusterA";
  executor.hostname = "login01";
  executor.set_flag(mhpc::ExecutorSummaryFlag::k_slurm_available, true);
  executor.set_flag(mhpc::ExecutorSummaryFlag::k_ping_ok, true);
  executor.slurm_version = "24.05.1";
  view.executors.push_back(executor);

  const std::string open = mhpc::render_main_page(view);
  CHECK(open.find("2 MCP access token(s)") != std::string::npos);
  CHECK(open.find("clusterA") != std::string::npos);
  CHECK(open.find("24.05.1") != std::string::npos);
  CHECK(open.find("/ui/executors/exec-1") != std::string::npos);
}

TEST_CASE("executor cards report the real-time status and escape names") {
  mhpc::ExecutorSummary connected{};
  connected.executor_id = "e1";
  connected.name = "prod";
  connected.set_flag(mhpc::ExecutorSummaryFlag::k_ping_ok, true);
  connected.ping_rtt_ms = 12;

  const std::string table = mhpc::render_executor_table({connected});
  CHECK(table.find("status-connected") != std::string::npos);
  CHECK(table.find(">connected<") != std::string::npos);
  CHECK(table.find("12 ms") != std::string::npos);

  connected.set_flag(mhpc::ExecutorSummaryFlag::k_ping_ok, false);
  connected.missed_pings = 4U;
  const std::string unreachable = mhpc::render_executor_table({connected});
  CHECK(unreachable.find("status-unreachable") != std::string::npos);
  CHECK(unreachable.find("4 missed ping(s)") != std::string::npos);

  mhpc::ExecutorSummary hostile{};
  hostile.executor_id = "e2";
  hostile.name = "<img src=x onerror=alert(1)>";
  const std::string escaped = mhpc::render_executor_table({hostile});
  CHECK(escaped.find("<img") == std::string::npos);
  CHECK(escaped.find("&lt;img") != std::string::npos);
}

TEST_CASE("executor page renders the profile editor and polls the overview") {
  mhpc::ExecutorSummary summary{};
  summary.executor_id = "e1";
  summary.name = "prod";
  summary.set_flag(mhpc::ExecutorSummaryFlag::k_ping_ok, true);

  mhpc::ExecutorProfile profile{};
  profile.name = "prod-profile";
  profile.partition = "gpu";
  profile.workdir_prefixes = {"/scratch/alice"};

  const std::string page = mhpc::render_executor_page(summary, profile);
  CHECK(page.find("hx-get=\"/ui/executors/e1/overview\"") != std::string::npos);
  CHECK(page.find("hx-trigger=\"load, every 10s\"") != std::string::npos);
  CHECK(page.find("hx-post=\"/ui/executors/e1/profile\"") != std::string::npos);
  CHECK(page.find("value=\"prod-profile\"") != std::string::npos);
  CHECK(page.find("/scratch/alice") != std::string::npos);
}

TEST_CASE("executor overview renders CPU, RAM, architecture and the Slurm tables") {
  mhpc::ExecutorOverviewView view{};
  view.summary.executor_id = "e1";
  view.has_host_info = true;
  view.host.hostname = "<login01>";
  view.host.username = "alice";
  view.host.arch = "x86_64";
  view.host.os_name = "Debian 13";
  view.host.cpu_model = "AMD EPYC 7763";
  view.host.cpu_cores = 64U;
  view.host.cpu_threads = 128U;
  view.host.load_1 = 1.25;
  view.host.memory_total_mb = 262144U;
  view.host.memory_available_mb = 131072U;
  view.host.uptime_sec = 90061U;

  mhpc::PartitionInfo partition{};
  partition.name = "gpu";
  partition.state = "up";
  partition.nodes_total = 8U;
  partition.nodes_allocated = 3U;
  partition.cpus_total = 512U;
  partition.cpus_allocated = 192U;
  view.partitions.push_back(partition);

  mhpc::NodeInfo node{};
  node.name = "node01";
  node.partition = "gpu";
  node.state = "mixed";
  node.cpus_total = 64U;
  node.cpus_allocated = 32U;
  node.memory_mb = 262144U;
  view.nodes.push_back(node);

  mhpc::JobInfo job{};
  job.job_id = "12345";
  job.name = "train";
  job.partition = "gpu";
  job.state = "RUNNING";
  job.cpus = 8U;
  job.time_used = "00:10:00";
  view.jobs.push_back(job);

  const std::string overview = mhpc::render_executor_overview(view);
  CHECK(overview.find("&lt;login01&gt;") != std::string::npos);
  CHECK(overview.find("x86_64") != std::string::npos);
  CHECK(overview.find("AMD EPYC 7763") != std::string::npos);
  CHECK(overview.find("1.25") != std::string::npos);
  CHECK(overview.find("262144 MB total") != std::string::npos);
  CHECK(overview.find("1d 01h 01m") != std::string::npos);
  CHECK(overview.find("3/8") != std::string::npos);
  CHECK(overview.find("192/512") != std::string::npos);
  CHECK(overview.find("node01") != std::string::npos);
  CHECK(overview.find("12345") != std::string::npos);
  CHECK(overview.find("00:10:00") != std::string::npos);
}

TEST_CASE("overview surfaces executor errors") {
  mhpc::ExecutorOverviewView view{};
  view.error = "<boom>";
  const std::string overview = mhpc::render_executor_overview(view);
  CHECK(overview.find("&lt;boom&gt;") != std::string::npos);
  CHECK(overview.find("Host information unavailable") != std::string::npos);
}

TEST_CASE("tokens page creates scoped tokens and never re-renders the secret") {
  mhpc::ExecutorSummary executor{};
  executor.executor_id = "exec-1";
  executor.name = "prod";

  mhpc::McpTokenRecord token{};
  token.id = "tok-1";
  token.secret = "0011223344556677889900aabbccddeeff";
  token.label = "agent-a";
  token.executor_ids = {"exec-1"};

  mhpc::TokenPageView view{};
  view.tokens.push_back(token);
  view.executors.push_back(executor);

  const std::string page = mhpc::render_tokens_page(view);
  CHECK(page.find("hx-post=\"/ui/mcp-tokens/create\"") != std::string::npos);
  CHECK(page.find("name=\"executor_id\" value=\"exec-1\"") != std::string::npos);
  CHECK(page.find("name=\"all_executors\"") != std::string::npos);
  CHECK(page.find("agent-a") != std::string::npos);
  CHECK(page.find("hx-post=\"/ui/mcp-tokens/tok-1/revoke\"") != std::string::npos);
  CHECK(page.find(token.secret) == std::string::npos);
  CHECK(page.find(token.fingerprint()) != std::string::npos);

  view.created_secret = "deadbeefcafe";
  view.created_label = "agent-b";
  const std::string fragment = mhpc::render_token_list(view);
  CHECK(fragment.find("deadbeefcafe") != std::string::npos);
  CHECK(fragment.find("agent-b") != std::string::npos);
}

TEST_CASE("log fragments render the job id and stream") {
  const std::string fragment = mhpc::render_log_fragment("123", "stdout", "hello <world>");
  CHECK(fragment.find("123 stdout") != std::string::npos);
  CHECK(fragment.find("hello &lt;world&gt;") != std::string::npos);
}
