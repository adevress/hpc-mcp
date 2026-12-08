#include <doctest/doctest.h>

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <mhpc/sandbox.hpp>

namespace {

struct TempTree {
  std::string root;
  std::string read_only;
  std::string writable;
};

[[nodiscard]] TempTree make_tree() {
  char templ[] = "/tmp/mhpc-sandbox-XXXXXX";
  char* made = ::mkdtemp(templ);
  REQUIRE(made != nullptr);
  TempTree tree{};
  tree.root = made;
  tree.read_only = tree.root + "/ro";
  tree.writable = tree.root + "/rw";
  REQUIRE(::mkdir(tree.read_only.c_str(), 0755) == 0);
  REQUIRE(::mkdir(tree.writable.c_str(), 0755) == 0);
  const int read_only_fd = ::open((tree.read_only + "/data.txt").c_str(), O_CREAT | O_WRONLY, 0644);
  REQUIRE(read_only_fd >= 0);
  ::close(read_only_fd);
  const int writable_fd = ::open((tree.writable + "/data.txt").c_str(), O_CREAT | O_WRONLY, 0644);
  REQUIRE(writable_fd >= 0);
  ::close(writable_fd);
  return tree;
}

[[nodiscard]] bool contains(const std::vector<std::string>& argv, std::string_view value) {
  for (const std::string& element : argv) {
    if (element == value) {
      return true;
    }
  }
  return false;
}

} // namespace

TEST_CASE("default sandbox policy is safe") {
  const mhpc::SandboxPolicy policy = mhpc::SandboxPolicy::make_default("/tmp/work");
  CHECK(policy.flag(mhpc::SandboxFlag::k_unshare_user));
  CHECK(policy.flag(mhpc::SandboxFlag::k_unshare_pid));
  CHECK(policy.flag(mhpc::SandboxFlag::k_die_with_parent));
  CHECK(policy.flag(mhpc::SandboxFlag::k_clearenv));
  CHECK(!policy.flag(mhpc::SandboxFlag::k_allow_network));
  REQUIRE(policy.mounts.size() == 1U);
  CHECK(policy.mounts[0].mode == mhpc::MountMode::ReadWrite);
}

TEST_CASE("policy validation rejects a read-write root") {
  mhpc::SandboxPolicy policy{};
  policy.mounts.push_back(mhpc::MountRule{"/", mhpc::MountMode::ReadWrite});
  CHECK(!mhpc::validate_policy(policy).has_value());
}

TEST_CASE("PathJail confines reads and writes to the mounts") {
  const TempTree tree = make_tree();
  mhpc::SandboxPolicy policy{};
  policy.working_dir = tree.writable;
  policy.mounts.push_back(mhpc::MountRule{tree.read_only, mhpc::MountMode::ReadOnly});
  policy.mounts.push_back(mhpc::MountRule{tree.writable, mhpc::MountMode::ReadWrite});
  const mhpc::Result<mhpc::PathJail> jail = mhpc::PathJail::create(policy);
  REQUIRE(jail.has_value());

  CHECK(jail->validate_read(tree.read_only + "/data.txt").has_value());
  CHECK(!jail->validate_write(tree.read_only + "/data.txt").has_value());
  CHECK(jail->validate_write(tree.writable + "/new.txt").has_value());
  CHECK(jail->validate_read("data.txt").has_value()); // relative to working_dir
  CHECK(!jail->validate_read("../../etc/passwd").has_value());
}

TEST_CASE("PathJail rejects a symlink escaping the sandbox") {
  const TempTree tree = make_tree();
  const std::string link = tree.writable + "/escape";
  REQUIRE(::symlink("/etc/passwd", link.c_str()) == 0);
  mhpc::SandboxPolicy policy{};
  policy.working_dir = tree.writable;
  policy.mounts.push_back(mhpc::MountRule{tree.writable, mhpc::MountMode::ReadWrite});
  const mhpc::Result<mhpc::PathJail> jail = mhpc::PathJail::create(policy);
  REQUIRE(jail.has_value());
  CHECK(!jail->validate_read("escape").has_value());
}

TEST_CASE("bwrap argv carries the policy flags and mounts") {
  const TempTree tree = make_tree();
  mhpc::SandboxPolicy policy = mhpc::SandboxPolicy::make_default(tree.writable);
  policy.mounts.push_back(mhpc::MountRule{tree.read_only, mhpc::MountMode::ReadOnly});
  const std::vector<std::string> command{"echo", "hello"};
  const mhpc::Result<std::vector<std::string>> argv = mhpc::build_bwrap_argv(policy, "bwrap", command);
  REQUIRE(argv.has_value());
  CHECK(argv->front() == "bwrap");
  CHECK(contains(*argv, "--die-with-parent"));
  CHECK(contains(*argv, "--unshare-user"));
  CHECK(contains(*argv, "--unshare-pid"));
  CHECK(contains(*argv, "--unshare-net"));
  CHECK(contains(*argv, "--clearenv"));
  CHECK(contains(*argv, "/usr"));
  CHECK(contains(*argv, tree.read_only));
  CHECK(contains(*argv, tree.writable));
  CHECK(contains(*argv, "--chdir"));
  CHECK(contains(*argv, "--"));
  CHECK(contains(*argv, "hello"));
}

TEST_CASE("bwrap argv shares the network when allowed") {
  mhpc::SandboxPolicy policy = mhpc::SandboxPolicy::make_default("/tmp/work");
  policy.set_flag(mhpc::SandboxFlag::k_allow_network, true);
  const std::vector<std::string> command{"true"};
  const mhpc::Result<std::vector<std::string>> argv = mhpc::build_bwrap_argv(policy, "bwrap", command);
  REQUIRE(argv.has_value());
  CHECK(contains(*argv, "--share-net"));
  CHECK(!contains(*argv, "--unshare-net"));
}
