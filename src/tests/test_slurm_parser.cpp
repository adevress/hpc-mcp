#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <mhpc/slurm_parser.hpp>

TEST_CASE("parse sinfo partitions") {
  const std::string text = "debug*|up|1:00:00|4|0/2/2/4|8/64/0/72|1:00:00|100000|gpu:a100:4|\n"
                           "batch|up|infinite|16|16/0/0/16|0/256/0/256|infinite|256000||\n";
  const mhpc::Result<std::vector<mhpc::PartitionInfo>> partitions = mhpc::parse_sinfo_partitions(text);
  REQUIRE(partitions.has_value());
  REQUIRE(partitions->size() == 2U);
  CHECK((*partitions)[0].name == "debug");
  CHECK((*partitions)[0].is_default);
  CHECK((*partitions)[0].nodes_total == 4U);
  CHECK((*partitions)[0].cpus_total == 72U);
  CHECK((*partitions)[0].cpus_allocated == 8U);
  CHECK((*partitions)[0].cpus_idle == 64U);
  CHECK((*partitions)[0].cpus_other == 0U);
  CHECK((*partitions)[1].name == "batch");
  CHECK(!(*partitions)[1].is_default);
}

TEST_CASE("parse sinfo nodes and gres") {
  const std::string text = "node01|debug|idle|64|0/64/0/64|100000|0|gpu:a100:4|gpu:a100:0|ib,ssd|\n";
  const mhpc::Result<std::vector<mhpc::NodeInfo>> nodes = mhpc::parse_sinfo_nodes(text);
  REQUIRE(nodes.has_value());
  REQUIRE(nodes->size() == 1U);
  CHECK((*nodes)[0].name == "node01");
  CHECK((*nodes)[0].cpus_total == 64U);
  CHECK((*nodes)[0].cpus_idle == 64U);
  CHECK((*nodes)[0].features == "ib,ssd");
}

TEST_CASE("parse scontrol show node") {
  const std::string text =
      "NodeName=node01 Arch=aarch64 OS=Linux Sockets=2 CoresPerSocket=32 ThreadsPerCore=1 CPUTot=64 "
      "CPUAlloc=4 RealMemory=100000 AllocMem=8000 FreeMem=90000 Gres=gpu:a100:4 "
      "CfgTRES=cpu=64,mem=100000G,gres/gpu=4 AllocTRES=cpu=4,mem=8000M,gres/gpu=1 "
      "AvailableFeatures=ib,ssd ActiveFeatures=ib Partitions=debug State=IDLE";
  const mhpc::Result<mhpc::NodeHardware> hardware = mhpc::parse_scontrol_node(text);
  REQUIRE(hardware.has_value());
  CHECK(hardware->node_name == "node01");
  CHECK(hardware->sockets == 2U);
  CHECK(hardware->cpus_total == 64U);
  REQUIRE(hardware->gpus.size() == 1U);
  CHECK(hardware->gpus[0].type == "a100");
  CHECK(hardware->gpus[0].count == 4U);
  REQUIRE(!hardware->nics.empty());
  CHECK(hardware->nics[0] == "ib");
}

TEST_CASE("parse squeue tolerates a header row") {
  const std::string text =
      "JOBID|NAME|PARTITION|STATE|USER|ACCOUNT|QOS|NODES|TASKS|CPUS|TIME|TIME_LIMIT|REASON|WORKDIR|STDOUT|STDERR|\n"
      "12345|train|debug|RUNNING|alice|proj|normal|1|4|4|00:01:00|1:00:00|None|/home/alice|"
      "/home/alice/out.log|/home/alice/err.log|\n";
  const mhpc::Result<std::vector<mhpc::JobInfo>> jobs = mhpc::parse_squeue(text);
  REQUIRE(jobs.has_value());
  REQUIRE(jobs->size() == 1U);
  CHECK((*jobs)[0].job_id == "12345");
  CHECK((*jobs)[0].state == "RUNNING");
  CHECK((*jobs)[0].cpus == 4U);
  CHECK((*jobs)[0].stdout_path == "/home/alice/out.log");
}

TEST_CASE("squeue argv asks for no header") {
  const std::vector<std::string> argv = mhpc::squeue_argv(false, "");
  bool has_noheader = false;
  for (const std::string& element : argv) {
    if (element == "-h") {
      has_noheader = true;
    }
  }
  CHECK(has_noheader);
}

TEST_CASE("parse scontrol show job") {
  const std::string text =
      "JobId=12345 JobName=train Partition=debug JobState=RUNNING Account=proj QOS=normal Reason=None "
      "NumNodes=1 NumTasks=4 NumCPUs=4 WorkDir=/home/alice StdOut=/home/alice/out.log "
      "StdErr=/home/alice/err.log TimeLimit=1:00:00 RunTime=00:01:00 ExitCode=0:0";
  const mhpc::Result<mhpc::JobInfo> job = mhpc::parse_scontrol_job(text);
  REQUIRE(job.has_value());
  CHECK(job->job_id == "12345");
  CHECK(job->state == "RUNNING");
  CHECK(job->source == "scontrol");
}

TEST_CASE("parse sacct skips batch child rows") {
  const std::string text =
      "12345.batch|train|debug|proj|normal|COMPLETED|0:0|00:02:00|1:00:00|1|4|/home/alice|/home/a|/home/e\n"
      "12345|train|debug|proj|normal|COMPLETED|0:0|00:02:00|1:00:00|1|4|/home/alice|/home/a|/home/e\n";
  const mhpc::Result<mhpc::JobInfo> job = mhpc::parse_sacct(text);
  REQUIRE(job.has_value());
  CHECK(job->job_id == "12345");
  CHECK(job->exit_code == "0:0");
  CHECK(job->source == "sacct");
}

TEST_CASE("parse sbatch parsable output") {
  CHECK(mhpc::parse_sbatch_output("12345")->job_id == "12345");
  CHECK(mhpc::parse_sbatch_output("12345;clusterA")->cluster == "clusterA");
  CHECK(!mhpc::parse_sbatch_output("not-an-id").has_value());
}

TEST_CASE("input validation rejects injection") {
  CHECK(mhpc::validate_job_id("12345").has_value());
  CHECK(mhpc::validate_job_id("12345_7").has_value());
  CHECK(!mhpc::validate_job_id("12;rm -rf /").has_value());
  CHECK(!mhpc::validate_job_id("-1").has_value());
  CHECK(mhpc::validate_identifier("debug", "partition").has_value());
  CHECK(!mhpc::validate_identifier("--export=ALL", "partition").has_value());
  CHECK(!mhpc::validate_identifier("a b", "partition").has_value());
  CHECK(!mhpc::validate_node_name("node;rm").has_value());
}

TEST_CASE("sbatch argv is built from the validated spec") {
  mhpc::JobSubmitSpec spec{};
  spec.script = "#!/bin/bash\necho hi\n";
  spec.partition = "debug";
  spec.nodes = 2;
  spec.ntasks = 8;
  spec.mem = "4G";
  spec.set_flag(mhpc::JobSubmitFlag::k_exclusive, true);
  CHECK(mhpc::validate_submit_spec(spec).has_value());
  const std::vector<std::string> argv = mhpc::sbatch_argv(spec);
  REQUIRE(!argv.empty());
  CHECK(argv[0] == "sbatch");
  CHECK(argv[1] == "--parsable");
  const auto has = [&argv](std::string_view value) {
    for (const std::string& element : argv) {
      if (element == value) {
        return true;
      }
    }
    return false;
  };
  CHECK(has("--exclusive"));
  CHECK(has("-p"));
  CHECK(has("-n"));
  CHECK(has("-N"));
  CHECK(has("--mem=4G"));
}

TEST_CASE("submission spec validation rejects bad options") {
  mhpc::JobSubmitSpec empty{};
  CHECK(!mhpc::validate_submit_spec(empty).has_value()); // empty script
  mhpc::JobSubmitSpec bad_mem{};
  bad_mem.script = "ok";
  bad_mem.mem = "-1GB";
  CHECK(!mhpc::validate_submit_spec(bad_mem).has_value());
  mhpc::JobSubmitSpec bad_time{};
  bad_time.script = "ok";
  bad_time.time_limit = "1h;rm";
  CHECK(!mhpc::validate_submit_spec(bad_time).has_value());
}

TEST_CASE("cluster control argv builders keep every argument separate") {
  const std::vector<std::string> cancel = mhpc::scancel_argv("12345");
  REQUIRE(cancel.size() == 2U);
  CHECK(cancel[0] == "scancel");
  CHECK(cancel[1] == "12345");

  const std::vector<std::string> hold = mhpc::scontrol_hold_argv("12345");
  REQUIRE(hold.size() == 3U);
  CHECK(hold[0] == "scontrol");
  CHECK(hold[1] == "hold");
  CHECK(hold[2] == "12345");

  const std::vector<std::string> release = mhpc::scontrol_release_argv("12345_7");
  REQUIRE(release.size() == 3U);
  CHECK(release[1] == "release");
  CHECK(release[2] == "12345_7");

  const std::vector<std::string> drain =
      mhpc::scontrol_update_node_argv("node01", mhpc::NodeAction::Drain, "maintenance window");
  REQUIRE(drain.size() == 5U);
  CHECK(drain[0] == "scontrol");
  CHECK(drain[1] == "update");
  CHECK(drain[2] == "NodeName=node01");
  CHECK(drain[3] == "State=DRAIN");
  CHECK(drain[4] == "Reason=maintenance window");

  const std::vector<std::string> resume = mhpc::scontrol_update_node_argv("node01", mhpc::NodeAction::Resume, "");
  REQUIRE(resume.size() == 4U);
  CHECK(resume[3] == "State=RESUME");
}

TEST_CASE("node actions are parsed case-insensitively") {
  REQUIRE(mhpc::parse_node_action("drain").has_value());
  CHECK(*mhpc::parse_node_action("DRAIN") == mhpc::NodeAction::Drain);
  CHECK(*mhpc::parse_node_action(" Resume ") == mhpc::NodeAction::Resume);
  CHECK(!mhpc::parse_node_action("reboot").has_value());
  CHECK(!mhpc::parse_node_action("").has_value());
  CHECK(mhpc::validate_reason("hardware check").has_value());
  CHECK(!mhpc::validate_reason("bad\nreason").has_value());
}
