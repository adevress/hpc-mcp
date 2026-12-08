#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <dojio/ring_engine.hpp>
#include <mhpc/error.hpp>
#include <mhpc/sandbox.hpp>

namespace mhpc {

struct FsEntry {
  std::string name;
  std::string type; // "file" | "dir" | "symlink" | "other"
  std::uint64_t size = 0;
  std::string mode_octal;
  std::int64_t mtime_sec = 0;
};

struct FsListResult {
  std::string path;
  std::vector<FsEntry> entries;
};

struct FsReadRequest {
  std::string path;
  std::uint64_t offset = 0;
  std::uint64_t max_bytes = 65536;
};

struct FsReadResult {
  std::string path;
  std::string content;
  std::uint64_t total_bytes = 0;
  std::uint64_t next_offset = 0;
  bool truncated = false;
};

struct FsWriteResult {
  std::string path;
  std::uint64_t bytes_written = 0;
};

/// Sandboxed filesystem operations on the executor. Read/write/mkdir run on the
/// RingEngine through dojio (io_uring); directory listing uses the fast local
/// getdents/stat syscalls.
class SandboxFs {
public:
  using ListCallback = std::function<void(dojio::RingEngine&, Result<FsListResult>)>;
  using ReadCallback = std::function<void(dojio::RingEngine&, Result<FsReadResult>)>;
  using WriteCallback = std::function<void(dojio::RingEngine&, Result<FsWriteResult>)>;
  using MkdirCallback = std::function<void(dojio::RingEngine&, Result<void>)>;

  SandboxFs(dojio::RingEngine& ring, PathJail jail);

  void list(std::string path, ListCallback callback);
  void read(FsReadRequest request, ReadCallback callback);
  void write(std::string path, std::string content, bool create_parents, WriteCallback callback);
  void mkdir(std::string path, MkdirCallback callback);

  [[nodiscard]] const PathJail& jail() const noexcept { return jail_; }
  void set_jail(PathJail jail) { jail_ = std::move(jail); }

private:
  dojio::RingEngine& ring_;
  PathJail jail_;
};

/// Maps a dojio operation error to an MhpcError.
[[nodiscard]] MhpcError dojio_error_to_mhpc(const dojio::ErrorCode& error, std::string_view context);

} // namespace mhpc
