#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <mhpc/mcp_protocol.hpp>

TEST_CASE("the MCP surface advertises thirteen tools") {
  CHECK(mhpc::mcp_tools().size() == 13U);
  CHECK(mhpc::find_mcp_tool("slurm_submit_job") != nullptr);
  CHECK(mhpc::find_mcp_tool("sandbox_fs_write") != nullptr);
  CHECK(mhpc::find_mcp_tool("does_not_exist") == nullptr);
  for (const mhpc::McpToolDef& tool : mhpc::mcp_tools()) {
    CHECK(tool.input_schema.string_at("type").value_or("") == "object");
  }
}

TEST_CASE("jsonrpc request parsing enforces the protocol") {
  const mhpc::Result<mhpc::JsonRpcRequest> valid =
      mhpc::parse_jsonrpc_request(*mhpc::json_parse(R"({"jsonrpc":"2.0","id":1,"method":"ping"})"));
  REQUIRE(valid.has_value());
  CHECK(valid->method == "ping");
  CHECK(valid->has_id);
  CHECK(!valid->is_notification());

  const mhpc::Result<mhpc::JsonRpcRequest> notification =
      mhpc::parse_jsonrpc_request(*mhpc::json_parse(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"));
  REQUIRE(notification.has_value());
  CHECK(notification->is_notification());

  CHECK(!mhpc::parse_jsonrpc_request(*mhpc::json_parse(R"({"method":"ping"})")).has_value());
  CHECK(!mhpc::parse_jsonrpc_request(*mhpc::json_parse("[]")).has_value());
}

TEST_CASE("session store creates, finds and removes sessions") {
  mhpc::McpSessionStore store;
  const mhpc::Result<mhpc::McpSession> session = store.create("2025-03-26", "test");
  REQUIRE(session.has_value());
  CHECK(store.size() == 1U);
  CHECK(store.get(session->id) != nullptr);
  CHECK(store.get("missing") == nullptr);
  CHECK(store.remove(session->id));
  CHECK(store.size() == 0U);
}

TEST_CASE("tool planning selects the executor and the RPC method") {
  mhpc::ExecutorSummary executor{};
  executor.executor_id = "exec-1";
  std::vector<mhpc::ExecutorSummary> executors{executor};

  const mhpc::Result<mhpc::ToolPlan> local =
      mhpc::plan_tool_call("cluster_list_executors", mhpc::Json::object(), executors);
  REQUIRE(local.has_value());
  CHECK(local->kind == mhpc::ToolPlanKind::LocalListExecutors);

  const mhpc::Result<mhpc::ToolPlan> remote =
      mhpc::plan_tool_call("sandbox_fs_read", *mhpc::json_parse(R"({"path":"/data/x"})"), executors);
  REQUIRE(remote.has_value());
  CHECK(remote->kind == mhpc::ToolPlanKind::Remote);
  CHECK(remote->rpc_method == "fs.read");
  CHECK(remote->executor_id == "exec-1");
  CHECK(remote->rpc_params.string_at("path").value_or("") == "/data/x");

  const mhpc::Result<mhpc::ToolPlan> no_executor =
      mhpc::plan_tool_call("cluster_list_executors", mhpc::Json::object(), {});
  REQUIRE(no_executor.has_value());
  CHECK(no_executor->kind == mhpc::ToolPlanKind::LocalListExecutors);
  executors.push_back(executor);
  CHECK(!mhpc::plan_tool_call("sandbox_fs_read", *mhpc::json_parse(R"({"path":"/x"})"), executors).has_value());
  CHECK(!mhpc::plan_tool_call("unknown_tool", mhpc::Json::object(), executors).has_value());
}

TEST_CASE("tool result envelopes carry content and isError") {
  mhpc::Json structured = mhpc::Json::object();
  structured.set("ok", mhpc::Json::boolean(true));
  const mhpc::Json success = mhpc::mcp_tool_success(structured);
  CHECK(!success.bool_at("isError").value_or(true));
  REQUIRE(success.find("content") != nullptr);
  CHECK(success.find("content")->array_items().size() == 1U);

  const mhpc::Json error = mhpc::mcp_tool_error("boom");
  CHECK(error.bool_at("isError").value_or(false));
}

TEST_CASE("initialize result advertises tools and the server name") {
  const mhpc::Json result = mhpc::mcp_initialize_result("0.1.0");
  CHECK(result.string_at("protocolVersion").value_or("") == "2025-03-26");
  REQUIRE(result.find("serverInfo") != nullptr);
  CHECK(result.find("serverInfo")->string_at("name").value_or("") == "mhpc");
  CHECK(mhpc::mcp_tools_list_result().find("tools")->array_items().size() == 13U);
}
