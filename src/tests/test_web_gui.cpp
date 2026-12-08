#include <doctest/doctest.h>

#include <string>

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

TEST_CASE("dashboard renders the tokens and executors") {
  mhpc::DashboardView view{};
  view.http_url = "http://127.0.0.1:8080";
  view.mcp_token = "deadbeef";
  view.tc_address = "tcABCD";
  mhpc::ExecutorSummary executor{};
  executor.executor_id = "exec-1";
  executor.name = "clusterA";
  executor.hostname = "login01";
  executor.set_flag(mhpc::ExecutorSummaryFlag::k_slurm_available, true);
  executor.slurm_version = "24.05.1";
  view.executors.push_back(executor);

  const std::string page = mhpc::render_dashboard_page(view);
  CHECK(page.find("deadbeef") != std::string::npos);
  CHECK(page.find("tcABCD") != std::string::npos);
  CHECK(page.find("clusterA") != std::string::npos);
  CHECK(page.find("24.05.1") != std::string::npos);
}

TEST_CASE("executor table escapes untrusted names") {
  mhpc::ExecutorSummary executor{};
  executor.executor_id = "e1";
  executor.name = "<img src=x onerror=alert(1)>";
  const std::string table = mhpc::render_executor_table({executor});
  CHECK(table.find("<img") == std::string::npos);
  CHECK(table.find("&lt;img") != std::string::npos);
}

TEST_CASE("log fragments render the job id and stream") {
  const std::string fragment = mhpc::render_log_fragment("123", "stdout", "hello <world>");
  CHECK(fragment.find("123 stdout") != std::string::npos);
  CHECK(fragment.find("hello &lt;world&gt;") != std::string::npos);
}
