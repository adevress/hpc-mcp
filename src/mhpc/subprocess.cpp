#include <mhpc/subprocess.hpp>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory_resource>
#include <string>
#include <utility>
#include <vector>

#include <dojio/dojio_memory.hpp>
#include <dojio/operations.hpp>
#include <dojio/timer.hpp>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace mhpc {

namespace {

constexpr std::size_t k_pipe_chunk = 64U * 1024U;

} // namespace

struct AsyncSubprocessRunner::State {
  dojio::RingEngine* ring = nullptr;
  SubprocessRequest request;
  ISubprocessRunner::Callback callback;
  SubprocessResult result;
  pid_t pid = -1;
  dojio::FileDescriptor out_fd{};
  dojio::FileDescriptor err_fd{};
  dojio::FileDescriptor in_fd{};
  std::size_t in_offset = 0;
  int open_streams = 0;
  bool finished = false;
};

void AsyncSubprocessRunner::read_next(dojio::SharedValue<State> state, dojio::FileDescriptor fd, bool is_stdout) {
  std::vector<std::byte> buffer(k_pipe_chunk);
  state->ring->submit(
      dojio::read(fd, std::move(buffer)),
      [state, fd, is_stdout](dojio::RingEngine&, dojio::Result<dojio::ReadResult<std::vector<std::byte>>> result) {
        if (!result || result->size == 0U) {
          state->ring->submit(dojio::close(fd), [](dojio::RingEngine&, dojio::Result<dojio::CloseResult>) {});
          state->open_streams -= 1;
          if (state->open_streams <= 0) {
            try_reap(state);
          }
          return;
        }
        std::string* target = is_stdout ? &state->result.stdout_text : &state->result.stderr_text;
        if (target->size() < state->request.max_output_bytes) {
          const std::size_t remaining = static_cast<std::size_t>(state->request.max_output_bytes) - target->size();
          const std::size_t count = std::min<std::size_t>(remaining, result->size);
          target->append(reinterpret_cast<const char*>(result->buffer.data()), count);
          if (count < result->size) {
            state->result.set_flag(SubprocessFlag::k_truncated, true);
          }
        } else {
          state->result.set_flag(SubprocessFlag::k_truncated, true);
        }
        read_next(state, fd, is_stdout);
      });
}

void AsyncSubprocessRunner::write_stdin(dojio::SharedValue<State> state) {
  if (state->in_offset >= state->request.stdin_data.size()) {
    state->ring->submit(dojio::close(state->in_fd), [](dojio::RingEngine&, dojio::Result<dojio::CloseResult>) {});
    state->in_fd = dojio::FileDescriptor{};
    return;
  }
  const std::size_t remaining = state->request.stdin_data.size() - state->in_offset;
  const std::size_t count = std::min<std::size_t>(remaining, k_pipe_chunk);
  std::vector<std::byte> data(count);
  std::memcpy(data.data(), state->request.stdin_data.data() + state->in_offset, count);
  state->in_offset += count;
  state->ring->submit(dojio::write(state->in_fd, std::move(data)),
                      [state](dojio::RingEngine&, dojio::Result<dojio::WriteResult<std::vector<std::byte>>> result) {
                        if (!result) {
                          state->ring->submit(dojio::close(state->in_fd),
                                              [](dojio::RingEngine&, dojio::Result<dojio::CloseResult>) {});
                          state->in_fd = dojio::FileDescriptor{};
                          return;
                        }
                        write_stdin(state);
                      });
}

void AsyncSubprocessRunner::try_reap(dojio::SharedValue<State> state) {
  if (state->finished) {
    return;
  }
  int status = 0;
  const pid_t reaped = ::waitpid(state->pid, &status, WNOHANG);
  if (reaped == state->pid) {
    if (WIFEXITED(status)) {
      state->result.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
      state->result.exit_code = 128 + WTERMSIG(status);
    } else {
      state->result.exit_code = -1;
    }
    finish(state, Status{});
    return;
  }
  state->ring->submit(dojio::Timer{std::chrono::milliseconds(10)},
                      [state](dojio::RingEngine&, dojio::Result<dojio::TimeoutResult>) { try_reap(state); });
}

void AsyncSubprocessRunner::finish(dojio::SharedValue<State> state, Result<void> outcome) {
  if (state->finished) {
    return;
  }
  state->finished = true;
  if (!outcome) {
    state->callback(*state->ring, outcome.error());
    return;
  }
  state->callback(*state->ring, state->result);
}

void AsyncSubprocessRunner::run(dojio::RingEngine& ring, SubprocessRequest request, Callback callback) {
  if (request.argv.empty()) {
    callback(ring, make_error(ErrorOpcode::InvalidArgument, "empty subprocess argv"));
    return;
  }
  auto state = dojio::SharedValue<State>::make(std::pmr::get_default_resource());
  state->ring = &ring;
  state->request = std::move(request);
  state->callback = std::move(callback);

  int in_pipe[2] = {-1, -1};
  int out_pipe[2] = {-1, -1};
  int err_pipe[2] = {-1, -1};
  if (::pipe2(in_pipe, O_CLOEXEC) != 0 || ::pipe2(out_pipe, O_CLOEXEC) != 0 || ::pipe2(err_pipe, O_CLOEXEC) != 0) {
    for (const int fd : {in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) {
      if (fd >= 0) {
        ::close(fd);
      }
    }
    state->callback(ring, make_last_os_error(ErrorOpcode::SubprocessFailed, "pipe2 failed"));
    return;
  }

  std::vector<char*> raw;
  raw.reserve(state->request.argv.size() + 1U);
  for (std::string& element : state->request.argv) {
    raw.push_back(element.data());
  }
  raw.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, in_pipe[0], STDIN_FILENO);
  posix_spawn_file_actions_adddup2(&actions, out_pipe[1], STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&actions, err_pipe[1], STDERR_FILENO);
  posix_spawn_file_actions_addclose(&actions, in_pipe[1]);
  posix_spawn_file_actions_addclose(&actions, out_pipe[0]);
  posix_spawn_file_actions_addclose(&actions, err_pipe[0]);

  pid_t pid = -1;
  const int spawn_error =
      ::posix_spawnp(&pid, state->request.argv.front().c_str(), &actions, nullptr, raw.data(), environ);
  posix_spawn_file_actions_destroy(&actions);

  if (spawn_error != 0) {
    for (const int fd : {in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) {
      ::close(fd);
    }
    state->callback(ring, make_errno_error(ErrorOpcode::SubprocessFailed, "posix_spawn failed", spawn_error));
    return;
  }

  ::close(in_pipe[0]);
  ::close(out_pipe[1]);
  ::close(err_pipe[1]);

  state->pid = pid;
  state->out_fd = dojio::FileDescriptor{out_pipe[0]};
  state->err_fd = dojio::FileDescriptor{err_pipe[0]};
  state->in_fd = dojio::FileDescriptor{in_pipe[1]};
  state->open_streams = 2;

  read_next(state, state->out_fd, true);
  read_next(state, state->err_fd, false);
  if (state->request.stdin_data.empty()) {
    ::close(in_pipe[1]);
    state->in_fd = dojio::FileDescriptor{};
  } else {
    write_stdin(state);
  }

  state->ring->submit(dojio::Timer{state->request.timeout},
                      [state](dojio::RingEngine&, dojio::Result<dojio::TimeoutResult>) {
                        if (state->finished) {
                          return;
                        }
                        state->result.set_flag(SubprocessFlag::k_timed_out, true);
                        if (state->pid > 0) {
                          ::kill(state->pid, SIGKILL);
                        }
                        finish(state, make_error(ErrorOpcode::Timeout, "subprocess timed out"));
                      });
}

void MockSubprocessRunner::add_response(std::vector<std::string> argv_prefix, SubprocessResult result) {
  responses_.push_back(Canned{std::move(argv_prefix), std::move(result)});
}

void MockSubprocessRunner::add_failure(std::vector<std::string> argv_prefix, MhpcError error) {
  responses_.push_back(Canned{std::move(argv_prefix), tl::unexpected(std::move(error))});
}

void MockSubprocessRunner::run(dojio::RingEngine& ring, SubprocessRequest request, Callback callback) {
  calls_.push_back(request.argv);
  for (const Canned& canned : responses_) {
    if (canned.prefix.size() > request.argv.size()) {
      continue;
    }
    bool matches = true;
    for (std::size_t index = 0; index < canned.prefix.size(); index += 1) {
      if (request.argv[index] != canned.prefix[index]) {
        matches = false;
        break;
      }
    }
    if (matches) {
      if (canned.result) {
        callback(ring, *canned.result);
      } else {
        callback(ring, canned.result.error());
      }
      return;
    }
  }
  callback(ring, make_error(ErrorOpcode::NotFound, "MockSubprocessRunner: no canned response for: " +
                                                       (request.argv.empty() ? std::string{} : request.argv.front())));
}

} // namespace mhpc
