#include <mhpc/sandbox_fs.hpp>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory_resource>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <dirent.h>
#include <dojio/dojio_memory.hpp>
#include <dojio/operations.hpp>
#include <fcntl.h>
#include <fmt/format.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace mhpc {

MhpcError dojio_error_to_mhpc(const dojio::ErrorCode&, std::string_view context) {
  // dojio 0.5.0 keeps its ErrorCode description internal; report the context.
  return make_error(ErrorOpcode::IoFailure, std::string{context} + ": I/O operation failed");
}

namespace {

constexpr std::size_t k_io_chunk = 256U * 1024U;

[[nodiscard]] constexpr std::int32_t read_flags() { return O_RDONLY | O_NOFOLLOW | O_CLOEXEC; }
[[nodiscard]] constexpr std::int32_t write_flags() { return O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC; }

void close_fd(dojio::RingEngine& ring, dojio::FileDescriptor fd) {
  if (fd) {
    ring.submit(dojio::close(fd), [](dojio::RingEngine&, dojio::Result<dojio::CloseResult>) {});
  }
}

/// Creates every missing parent directory of an absolute path (fast local mkdir).
Status ensure_parents(std::string_view absolute_path) {
  std::string prefix;
  std::size_t index = 1;
  while (index <= absolute_path.size()) {
    const std::size_t slash = absolute_path.find('/', index);
    const std::size_t end = slash == std::string_view::npos ? absolute_path.size() : slash;
    prefix.assign(absolute_path.substr(0, end));
    if (!prefix.empty() && prefix != "/") {
      if (::mkdir(prefix.c_str(), 0755) != 0 and errno != EEXIST) {
        return make_last_os_error(ErrorOpcode::IoFailure, "mkdir failed: " + prefix);
      }
    }
    if (slash == std::string_view::npos) {
      break;
    }
    index = slash + 1U;
  }
  return {};
}

struct ReadState {
  dojio::RingEngine* ring = nullptr;
  FsReadRequest request;
  SandboxFs::ReadCallback callback;
  dojio::FileDescriptor fd{};
  std::uint64_t total_bytes = 0;
};

void read_on_open(dojio::SharedValue<ReadState> state, dojio::FileDescriptor fd);
void read_on_stat(dojio::SharedValue<ReadState> state, std::uint64_t total_bytes);
void read_finish(dojio::SharedValue<ReadState> state, std::string content, bool truncated);

void read_on_open(dojio::SharedValue<ReadState> state, dojio::FileDescriptor fd) {
  state->fd = fd;
  state->ring->submit(dojio::fstat(fd),
                      [state](dojio::RingEngine&, dojio::Result<dojio::FstatResult> result) {
                        if (!result) {
                          const MhpcError error = dojio_error_to_mhpc(result.error(), "fstat");
                          close_fd(*state->ring, state->fd);
                          state->callback(*state->ring, error);
                          return;
                        }
                        const std::uint64_t size = static_cast<std::uint64_t>(result->st_size);
                        read_on_stat(state, size);
                      });
}

void read_on_stat(dojio::SharedValue<ReadState> state, std::uint64_t total_bytes) {
  state->total_bytes = total_bytes;
  std::uint64_t remaining = 0;
  if (state->request.offset < total_bytes) {
    remaining = total_bytes - state->request.offset;
  }
  const std::uint64_t to_read = std::min<std::uint64_t>(state->request.max_bytes, remaining);
  if (to_read == 0U) {
    read_finish(state, {}, false);
    return;
  }
  std::vector<std::byte> buffer(static_cast<std::size_t>(to_read));
  state->ring->submit(
      dojio::pread(state->fd, state->request.offset, std::move(buffer)),
      [state, to_read](dojio::RingEngine&, dojio::Result<dojio::PreadResult<std::vector<std::byte>>> result) {
        if (!result) {
          const MhpcError error = dojio_error_to_mhpc(result.error(), "read");
          close_fd(*state->ring, state->fd);
          state->callback(*state->ring, error);
          return;
        }
        std::string content(reinterpret_cast<const char*>(result->buffer.data()),
                            static_cast<std::size_t>(result->size));
        const bool truncated = result->size == to_read && (state->request.offset + result->size) < state->total_bytes;
        read_finish(state, std::move(content), truncated);
      });
}

void read_finish(dojio::SharedValue<ReadState> state, std::string content, bool truncated) {
  FsReadResult result{};
  result.path = state->request.path;
  result.total_bytes = state->total_bytes;
  result.next_offset = state->request.offset + static_cast<std::uint64_t>(content.size());
  result.truncated = truncated;
  result.content = std::move(content);
  close_fd(*state->ring, state->fd);
  state->callback(*state->ring, result);
}

struct WriteState {
  dojio::RingEngine* ring = nullptr;
  std::string path;
  std::string content;
  std::uint64_t offset = 0;
  SandboxFs::WriteCallback callback;
  dojio::FileDescriptor fd{};
};

void write_next(dojio::SharedValue<WriteState> state);

void write_next(dojio::SharedValue<WriteState> state) {
  if (state->offset >= state->content.size()) {
    close_fd(*state->ring, state->fd);
    FsWriteResult result{};
    result.path = state->path;
    result.bytes_written = static_cast<std::uint64_t>(state->content.size());
    state->callback(*state->ring, result);
    return;
  }
  const std::size_t remaining = state->content.size() - static_cast<std::size_t>(state->offset);
  const std::size_t count = std::min<std::size_t>(remaining, k_io_chunk);
  std::vector<std::byte> data(count);
  std::memcpy(data.data(), state->content.data() + state->offset, count);
  const std::uint64_t offset = state->offset;
  state->offset += count;
  state->ring->submit(dojio::pwrite(state->fd, offset, std::move(data)),
                      [state](dojio::RingEngine&, dojio::Result<dojio::PwriteResult<std::vector<std::byte>>> result) {
                        if (!result) {
                          const MhpcError error = dojio_error_to_mhpc(result.error(), "write");
                          close_fd(*state->ring, state->fd);
                          state->callback(*state->ring, error);
                          return;
                        }
                        write_next(state);
                      });
}

} // namespace

SandboxFs::SandboxFs(dojio::RingEngine& ring, PathJail jail) : ring_(ring), jail_(std::move(jail)) {}

void SandboxFs::read(FsReadRequest request, ReadCallback callback) {
  Result<std::string> resolved = jail_.validate_read(request.path);
  if (!resolved) {
    callback(ring_, resolved.error());
    return;
  }
  auto state = dojio::SharedValue<ReadState>::make(std::pmr::get_default_resource());
  state->ring = &ring_;
  state->request = std::move(request);
  state->request.path = *resolved;
  state->callback = std::move(callback);
  ring_.submit(dojio::open_at(*resolved, read_flags(), static_cast<std::uint32_t>(0644)),
               [state](dojio::RingEngine&, dojio::Result<dojio::OpenAtResult> result) {
                 if (!result) {
                   state->callback(*state->ring, dojio_error_to_mhpc(result.error(), "open"));
                   return;
                 }
                 read_on_open(state, result->fd);
               });
}

void SandboxFs::write(std::string path, std::string content, bool create_parents, WriteCallback callback) {
  Result<std::string> resolved = jail_.validate_write(path);
  if (!resolved) {
    callback(ring_, resolved.error());
    return;
  }
  if (create_parents) {
    const std::size_t slash = resolved->find_last_of('/');
    if (slash != std::string::npos && slash > 0U) {
      Status status = ensure_parents(std::string_view{*resolved}.substr(0, slash));
      if (!status) {
        callback(ring_, status.error());
        return;
      }
    }
  }
  auto state = dojio::SharedValue<WriteState>::make(std::pmr::get_default_resource());
  state->ring = &ring_;
  state->path = *resolved;
  state->content = std::move(content);
  state->callback = std::move(callback);
  ring_.submit(dojio::open_at(*resolved, write_flags(), static_cast<std::uint32_t>(0644)),
               [state](dojio::RingEngine&, dojio::Result<dojio::OpenAtResult> result) {
                 if (!result) {
                   state->callback(*state->ring, dojio_error_to_mhpc(result.error(), "open"));
                   return;
                 }
                 state->fd = result->fd;
                 write_next(state);
               });
}

void SandboxFs::mkdir(std::string path, MkdirCallback callback) {
  Result<std::string> resolved = jail_.validate_write(path);
  if (!resolved) {
    callback(ring_, resolved.error());
    return;
  }
  const std::string target = *resolved;
  ring_.submit(dojio::mkdir_at(target, static_cast<std::uint32_t>(0755)),
               [callback, target](dojio::RingEngine& ring, dojio::Result<void> result) {
                 if (!result) {
                   if (::access(target.c_str(), F_OK) == 0) {
                     callback(ring, Status{});
                     return;
                   }
                   callback(ring, dojio_error_to_mhpc(result.error(), "mkdir"));
                   return;
                 }
                 callback(ring, Status{});
               });
}

void SandboxFs::list(std::string path, ListCallback callback) {
  Result<std::string> resolved = jail_.validate_read(path);
  if (!resolved) {
    callback(ring_, resolved.error());
    return;
  }
  DIR* directory = ::opendir(resolved->c_str());
  if (directory == nullptr) {
    callback(ring_, make_last_os_error(ErrorOpcode::IoFailure, "opendir failed: " + *resolved));
    return;
  }
  FsListResult result{};
  result.path = *resolved;
  while (const dirent* entry = ::readdir(directory)) {
    const std::string name = entry->d_name;
    if (name == "." || name == "..") {
      continue;
    }
    const std::string full = *resolved + "/" + name;
    struct stat stat_buffer {};
    if (::lstat(full.c_str(), &stat_buffer) != 0) {
      continue;
    }
    FsEntry item{};
    item.name = name;
    if (S_ISDIR(stat_buffer.st_mode)) {
      item.type = "dir";
    } else if (S_ISLNK(stat_buffer.st_mode)) {
      item.type = "symlink";
    } else if (S_ISREG(stat_buffer.st_mode)) {
      item.type = "file";
    } else {
      item.type = "other";
    }
    item.size = static_cast<std::uint64_t>(stat_buffer.st_size);
    item.mode_octal = fmt::format("{:o}", static_cast<std::uint32_t>(stat_buffer.st_mode) & 07777U);
    item.mtime_sec = static_cast<std::int64_t>(stat_buffer.st_mtime);
    result.entries.push_back(std::move(item));
  }
  ::closedir(directory);
  std::sort(result.entries.begin(), result.entries.end(),
            [](const FsEntry& lhs, const FsEntry& rhs) { return lhs.name < rhs.name; });
  callback(ring_, std::move(result));
}

} // namespace mhpc
