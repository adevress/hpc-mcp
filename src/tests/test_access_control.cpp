#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <mhpc/access_control.hpp>
#include <mhpc/mcp_protocol.hpp>

TEST_CASE("workdir prefixes are normalized and matched") {
  const mhpc::Result<std::string> prefix = mhpc::normalize_workdir_prefix(" /scratch//alice/ ");
  REQUIRE(prefix.has_value());
  CHECK(*prefix == "/scratch/alice");
  CHECK(!mhpc::normalize_workdir_prefix("scratch").has_value());
  CHECK(!mhpc::normalize_workdir_prefix("/scratch/../etc").has_value());
  CHECK(!mhpc::normalize_workdir_prefix("").has_value());

  CHECK(mhpc::path_has_prefix("/scratch/alice/run1", "/scratch/alice"));
  CHECK(mhpc::path_has_prefix("/scratch/alice", "/scratch/alice"));
  CHECK(!mhpc::path_has_prefix("/scratch/alice2", "/scratch/alice"));
  CHECK(!mhpc::path_has_prefix("/etc/passwd", "/scratch/alice"));

  CHECK(mhpc::check_workdir_prefixes({}, "anything").has_value());
  CHECK(mhpc::check_workdir_prefixes({"/scratch/alice"}, "/scratch/alice/job").has_value());
  CHECK(!mhpc::check_workdir_prefixes({"/scratch/alice"}, "/home/bob/job").has_value());
  CHECK(!mhpc::check_workdir_prefixes({"/scratch/alice"}, "relative/job").has_value());
}

TEST_CASE("split_workdir_prefixes accepts textarea and comma input") {
  const mhpc::Result<std::vector<std::string>> prefixes = mhpc::split_workdir_prefixes("/a\n/b/c,\n  /d  \n");
  REQUIRE(prefixes.has_value());
  REQUIRE(prefixes->size() == 3U);
  CHECK((*prefixes)[0] == "/a");
  CHECK((*prefixes)[1] == "/b/c");
  CHECK((*prefixes)[2] == "/d");
  CHECK(!mhpc::split_workdir_prefixes("relative").has_value());
}

TEST_CASE("profile JSON round-trips and merges") {
  mhpc::ExecutorProfile profile{};
  profile.name = "prod";
  profile.partition = "long";
  profile.account = "proj";
  profile.workdir_prefixes = {"/scratch/alice"};
  const mhpc::Json encoded = mhpc::profile_to_json(profile);
  const mhpc::Result<mhpc::ExecutorProfile> decoded = mhpc::profile_from_json(encoded, mhpc::ExecutorProfile{});
  REQUIRE(decoded.has_value());
  CHECK(decoded->name == "prod");
  CHECK(decoded->partition == "long");
  REQUIRE(decoded->workdir_prefixes.size() == 1U);
  CHECK(decoded->workdir_prefixes.front() == "/scratch/alice");

  const mhpc::Json patch = *mhpc::json_parse(R"({"qos":"debug"})");
  const mhpc::Result<mhpc::ExecutorProfile> merged = mhpc::profile_from_json(patch, *decoded);
  REQUIRE(merged.has_value());
  CHECK(merged->qos == "debug");
  CHECK(merged->name == "prod");

  const mhpc::Json bad = *mhpc::json_parse(R"({"workdir_prefixes":["relative"]})");
  CHECK(!mhpc::profile_from_json(bad, *decoded).has_value());
}

TEST_CASE("the profile bounds the paths and fills the defaults of tools") {
  mhpc::ExecutorProfile profile{};
  profile.partition = "gpu";
  profile.account = "science";
  profile.workdir_prefixes = {"/scratch/alice"};

  mhpc::Json submit = *mhpc::json_parse(R"({"script":"#!/bin/sh\ntrue\n"})");
  REQUIRE(mhpc::apply_profile_to_tool_call("slurm_submit_job", profile, submit).has_value());
  CHECK(submit.string_at("partition").value_or("") == "gpu");
  CHECK(submit.string_at("account").value_or("") == "science");
  CHECK(submit.string_at("working_dir").value_or("") == "/scratch/alice");

  mhpc::Json escaped = *mhpc::json_parse(R"({"script":"true","working_dir":"/etc"})");
  CHECK(!mhpc::apply_profile_to_tool_call("slurm_submit_job", profile, escaped).has_value());

  // Relative output paths stay allowed: they are anchored on the working dir.
  mhpc::Json relative =
      *mhpc::json_parse(R"({"script":"true","working_dir":"/scratch/alice","output_path":"slurm-%j.out"})");
  CHECK(mhpc::apply_profile_to_tool_call("slurm_submit_job", profile, relative).has_value());

  mhpc::Json read = *mhpc::json_parse(R"({"path":"/scratch/alice/out.log"})");
  CHECK(mhpc::apply_profile_to_tool_call("sandbox_fs_read", profile, read).has_value());
  mhpc::Json denied = *mhpc::json_parse(R"({"path":"/home/bob/secret"})");
  CHECK(!mhpc::apply_profile_to_tool_call("sandbox_fs_read", profile, denied).has_value());
  mhpc::Json unrelated = *mhpc::json_parse(R"({"path":"/home/bob/secret"})");
  CHECK(mhpc::apply_profile_to_tool_call("slurm_list_jobs", profile, unrelated).has_value());
}

TEST_CASE("MCP tokens are scoped to their executors") {
  mhpc::McpTokenStore store;
  CHECK(store.size() == 0U);
  CHECK(store.authenticate("anything") == nullptr);

  const mhpc::Result<mhpc::McpTokenRecord> scoped = store.create("agent", {"exec-1"}, false);
  REQUIRE(scoped.has_value());
  CHECK(scoped->secret.size() == 64U);
  CHECK(scoped->allows("exec-1"));
  CHECK(!scoped->allows("exec-2"));
  CHECK(store.size() == 1U);
  REQUIRE(store.authenticate(scoped->secret) != nullptr);
  CHECK(store.authenticate(scoped->secret)->label == "agent");
  CHECK(store.authenticate("wrong") == nullptr);

  const mhpc::Result<mhpc::McpTokenRecord> global = store.create("ops", {}, true);
  REQUIRE(global.has_value());
  CHECK(global->allows("anything"));
  CHECK(store.size() == 2U);

  CHECK(!store.create("empty", {}, false).has_value());

  CHECK(store.find(scoped->id) != nullptr);
  CHECK(store.revoke(scoped->id));
  CHECK(store.size() == 1U);
  CHECK(store.authenticate(scoped->secret) == nullptr);
  CHECK(!store.revoke("missing"));
  CHECK(store.records().size() == 1U);
}

TEST_CASE("executor profiles are stored per executor id") {
  mhpc::ExecutorProfileStore profiles;
  CHECK(profiles.find("exec-1") == nullptr);
  mhpc::ExecutorProfile profile{};
  profile.name = "prod";
  profiles.set("exec-1", profile);
  REQUIRE(profiles.find("exec-1") != nullptr);
  CHECK(profiles.find("exec-1")->name == "prod");

  mhpc::ExecutorProfile updated{};
  updated.name = "debug";
  profiles.set("exec-1", updated);
  REQUIRE(profiles.find("exec-1") != nullptr);
  CHECK(profiles.find("exec-1")->name == "debug");
  CHECK(profiles.entries().size() == 1U);

  profiles.remove("exec-1");
  CHECK(profiles.find("exec-1") == nullptr);
  CHECK(profiles.entries().empty());
}

TEST_CASE("executor status follows the ping bookkeeping") {
  mhpc::ExecutorSummary summary{};
  summary.set_flag(mhpc::ExecutorSummaryFlag::k_ping_ok, true);
  CHECK(mhpc::executor_status(summary) == mhpc::ExecutorStatus::Connected);
  CHECK(mhpc::executor_status_name(mhpc::ExecutorStatus::Connected) == "connected");

  summary.set_flag(mhpc::ExecutorSummaryFlag::k_ping_ok, false);
  summary.missed_pings = 1U;
  CHECK(mhpc::executor_status(summary) == mhpc::ExecutorStatus::Degraded);
  CHECK(mhpc::executor_status_name(mhpc::ExecutorStatus::Degraded) == "degraded");

  summary.missed_pings = 3U;
  CHECK(mhpc::executor_status(summary) == mhpc::ExecutorStatus::Unreachable);
  CHECK(mhpc::executor_status_name(mhpc::ExecutorStatus::Unreachable) == "unreachable");

  const mhpc::Json json = mhpc::executor_summary_to_json(summary);
  CHECK(json.string_at("status").value_or("") == "unreachable");
  CHECK(json.int_at("missed_pings").value_or(-1) == 3);
}
