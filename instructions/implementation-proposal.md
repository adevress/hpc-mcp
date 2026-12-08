### Oracle Consistency & Environment Check

*(Note: As the read-only `oracle` agent, I cannot write files directly. The complete `instructions/implementation-proposal.md` artifact is provided below in full so the parent session can write it verbatim to `/home/devresse/workspace/mcp-hpc/instructions/implementation-proposal.md`.)*

**Inherited decisions:**
- Single C++20 binary `mhpc` with two subcommands (`mhpc serve`, `mhpc executor`), static library `libmhpc.a`, namespace `mhpc`.
- Local server (`mhpc serve`) exposes a single HTTP port serving both Streamable-HTTP MCP (`/mcp`, token visible in WebGUI) and an HTMX WebGUI (token printed to stdout at startup).
- Server ↔ executor communication rides over a `tailpeer` encrypted tunnel (`mhpc serve` hosts `tailpeer::Server` and publishes the `tc...` capability address; one or more `mhpc executor` instances connect via `tailpeer::Client`).
- Executor detects Slurm and interacts via Slurm CLI tools; user-configured sandbox policies translate into both a filesystem `PathJail` and `bubblewrap` (`bwrap`) jails.
- Strict compliance with `dojio/misc/{CODE_GUIDELINES.md,DOJIO_USAGE_GUIDELINE.md,PACKAGING_GUIDELINES.md}`: C++20, single-threaded `dojio::RingEngine` CPS event loop (no blocking, no reference/`this` captures, `dojio::SharedValue`/`dojio::BoxPtr` instead of `std::shared_ptr`), `tl::expected` (`Result<T>`), no exceptions for control flow, fixed-width integers everywhere, `std::bitset` instead of multiple `bool` fields in structs, braced blocks, explicit enum underlying types, `libfmt`, `doctest`, `nanobench`, `cxxopts`, Nix (`flake.nix`, `default.nix`, `dependencies.nix`, `package.nix`).

**Critical environment & API findings verified from local checkouts and `/nix/store`:**
1. **`tailpeer` local vs GitHub Nix flake mismatch (important catch):** `origin/master` of `github:adevress/tailpeer` (`88cac74`) does *not* yet have `dependencies.nix` or `inputs.{dojio,kiwaii}` (it bundles its own older `dojio`). The local checkout `/home/devresse/workspace/tailpeer` (`7002389`, built and cached in `/nix/store/451xa46zmjv1vxymyhmig8i1msk0cjka-tailpeer-0.1.0`) **does** implement the `PACKAGING_GUIDELINES` split (`dependencies.nix`, `inputs.{dojio,kiwaii}.follows`, clean `tailpeer.pc` with `Requires: dojio` / `Requires.private: kiwaii`). Therefore `mcp-hpc`'s `flake.nix` must align with `dojio` (`cbf4af2a45a36a8b5e6c9bef021bc1eaf8c171e6`), `kiwaii` (`packaging` / `708f257eec5ce704af05894cdf63fefa49cf08a4`, cached in `/nix/store/04sdkalb4vln17zk16s7cg562km9i9x4-kiwaii-0.1.0`), and `tailpeer` via `path:/home/devresse/workspace/tailpeer` (until `tailpeer` `16f2bc2..7002389` is pushed to GitHub). Doing so reuses the cached `/nix/store` derivations and prevents duplicate/incompatible `dojio` ABIs.
2. **`kiwaii::http::HttpServer` async completion verified:** Both `/home/devresse/workspace/kiwaii` and `/nix/store/04sdkalb4vln17zk16s7cg562km9i9x4-kiwaii-0.1.0` expose `AsyncRequestHandler = std::function<void(const Request& request, RequestResponder respond)>` (`#define KIWAII_HAS_ASYNC_REQUEST_HANDLER 1`), plus `kiwaii::http::parse_multipart_body` for WebGUI file uploads. This lets `HttpServer` and `tailpeer::Server` share a **single** `dojio::RingEngine` with zero threads/locks and deferred HTTP responses completed when remote RPC replies arrive.
3. **Non-blocking Slurm/bwrap subprocess execution:** Because `DOJIO_USAGE_GUIDELINE.md` Rule #5 forbids blocking the `RingEngine` thread, subprocess execution cannot call `popen`/`system`/`waitpid(0)`. The proposal specifies a non-blocking `SubprocessRunner` using `posix_spawn` + `pipe2(O_CLOEXEC | O_NONBLOCK)` + `dojio::read`/`dojio::write` on the pipe FDs + `dojio::Timer` timeout + non-blocking `waitpid(WNOHANG)` polling on EOF.
4. **JSON without exceptions (simdjson):** `simdjson` is available in pinned `nixpkgs` (validated in `/nix/store` as `simdjson-4.6.8` + `-dev`). The MCP/JSON-RPC server uses `simdjson`'s DOM API (`simdjson::dom::parser::parse`) for *parsing*, wrapped in `src/mhpc/json_util.hpp` so every parse returns a `Result<Json>` instead of using exceptions for control flow. Serialization uses a small deterministic, escape-correct writer (`Json::dump`) so we never depend on exception-throwing builder paths. simdjson is the single JSON implementation for the whole process (MCP JSON-RPC and the executor RPC codec).
5. **Host tool availability:** `bubblewrap 0.9.0` (`/usr/bin/bwrap`), `gcc 13.3`, `clang++`, `cmake 3.28.3`, `ninja 1.11.1`, `nix 2.34.7` are installed; Slurm binaries are absent on this workstation, confirming that mocked subprocess tests + graceful `slurm_available = false` runtime degradation are mandatory for Milestone 1.

**Drift / contradiction check:**
- None against `instructions/design-doc.md`. Note that `mcp-hpc-runner.bak` used Python/FastAPI/PostgreSQL/Redis/`slurmrestd`; we explicitly do **not** adopt that stack, borrowing only its MCP tool naming/schemas, storage-prefix anti-traversal semantics, and HTMX fragment patterns.

**Risks to watch during implementation:**
- GCC LTO static archive linking (`libdojio.a`, `libkiwaii.a`, `libtailpeer.a`, `libmhpc.a`): must pass `gcc-ar`/`gcc-ranlib` and `-flto` at link time (or disable LTO uniformly for clang/sanitizer builds), mirroring `tailpeer/CMakeLists.txt` and `tailpeer/package.nix`.
- `-Werror=conversion` with `std::size_t` ↔ `std::uint64_t` and POSIX `int`/`ssize_t`: keep explicit `static_cast` at every boundary.
- `tailpeer.pc` does not list `-lsodium` in `Libs`; `external/CMakeLists.txt` must explicitly link `libsodium`, `openssl`, `zlib`, `fmt`, `dojio`, `kiwaii`, `tailpeer`, `Threads::Threads`.

**Need from main agent:**
- Write the artifact below to `/home/devresse/workspace/mcp-hpc/instructions/implementation-proposal.md`, then proceed with implementation (worker or direct) and reviewer pass.

---

# `mcp-hpc` (`mhpc`) — Detailed Implementation Proposal

## 1. Executive Summary & Scope

`mcp-hpc` ships a single C++20 static library (`libmhpc.a`) and CLI binary (`mhpc`) implementing an attended twin-process HPC cluster controller:

- **`mhpc serve`** (user workstation): Runs a single-threaded `dojio::RingEngine` hosting both:
  1. A `tailpeer::Server` that publishes a `tc...` capability address and accepts encrypted tunnel connections from one or more remote `mhpc executor` instances.
  2. A `kiwaii::http::HttpServer` (`AsyncRequestHandler`) exposing both the **Streamable-HTTP MCP server** (`/mcp`) and the **server-rendered HTMX WebGUI** (`/`, `/ui/...`) on one configurable HTTP port.
- **`mhpc executor`** (remote HPC login node): Runs a single-threaded `dojio::RingEngine` hosting a `tailpeer::Client` that connects outbound to the server's `tc...` address, registers cluster capabilities, executes Slurm CLI queries/submissions asynchronously (never blocking the ring), enforces the operator-configured `SandboxPolicy` via `PathJail` and `bubblewrap` (`bwrap`), and serves sandboxed file operations.

### 1.1 Milestone 1 Scope (First Implementable Deliverable)

Milestone 1 delivers a compiling, formatted, unit-tested, and locally runnable system covering the entire vertical slice:

1. **Build & Packaging:** Complete CMake + Nix (`flake.nix`, `default.nix`, `dependencies.nix`, `package.nix`, `mhpc.pc.in`, `Taskfile.yml`, `.clang-format`) conforming to `dojio/misc/PACKAGING_GUIDELINES.md`, building cleanly with GCC/Ninja inside `nix develop` and via `nix build .#mhpc` / `nix build .#tests`.
2. **CLI (`mhpc`):** `cxxopts`-based subcommand dispatch for `mhpc serve` and `mhpc executor` (plus `--help`, `--version`, `--verbose`).
3. **Server ↔ Executor RPC Protocol over `tailpeer`:** Versioned length-prefixed JSON-over-TCP framing on tunnel port `4201`, full-duplex multiplexed request/response correlation by `request_id`, executor hello/registration handshake, heartbeat/disconnect handling, and an abstract `RpcLink` transport seam enabling deterministic in-memory tests without external DERP relays.
4. **Authentication & Tokens:** CSPRNG (`libsodium` `randombytes_buf`) token generation and constant-time comparison (`sodium_memcmp`) for:
   - **WebGUI token:** Printed to `stdout` on `mhpc serve` startup; accepted via `/login` (sets `HttpOnly; SameSite=Strict` cookie) or `Authorization: Bearer`.
   - **MCP token:** Generated on startup, displayed & rotatable in WebGUI, required as `Authorization: Bearer <token>` on `/mcp`.
5. **Streamable-HTTP MCP Server (`/mcp`):** JSON-RPC 2.0 over `POST /mcp` (`initialize`, `notifications/initialized`, `ping`, `tools/list`, `tools/call`), `Mcp-Session-Id` lifecycle (`POST` / `DELETE /mcp`, `405` on `GET /mcp`), and **13 working MCP tools** covering executor discovery, Slurm partitions/nodes/hardware/jobs/submit/logs, and sandboxed filesystem operations + policy inspection.
6. **Slurm CLI Integration (Executor):** Non-blocking `SubprocessRunner` (`posix_spawn` + `pipe2` + `dojio::read`/`write` + `dojio::Timer`), Slurm CLI detection, injection-safe argv builders, and parsers for `sinfo`, `squeue`, `scontrol show node`, `scontrol show job`, `sbatch --parsable`, and `sacct`. Graceful degradation (`slurm_available = false`) when run on non-Slurm hosts.
7. **Sandbox (`PathJail` + `BwrapBuilder` + `SandboxFs`):** Policy model supporting `ro`/`rw`/`deny` path mounts, working directory, network toggle, and per-namespace unshare toggles (`user`, `pid`, `ipc`, `uts`, `cgroup`, `net`); canonicalization + symlink/traversal resistance; exact `bwrap` argv builder; async `dojio`-backed sandboxed directory listing, file read, file write, and log tailing; optional `bwrap` wrapping of submitted job scripts.
7b. **JSON (`mhpc::Json` + simdjson):** one internal JSON value type with a safe accessor API, parsed with `simdjson` and serialized by a deterministic writer; shared by the MCP JSON-RPC layer and the executor RPC codec. No third JSON library.
8. **HTMX WebGUI:** Server-rendered HTML + HTMX fragments with minimal/zero custom JS (vendored HTMX served locally at `/assets/htmx.min.js`, clean inline CSS): login page, dashboard (MCP token + copyable config snippet + `mhpc executor` connect command + live-polled connected executors), per-executor tabs for Resources & Node Hardware, Interactive File Browser + Upload/Download, Sandbox Policy Editor (with live `bwrap` preview), and Slurm Jobs + Log Viewer.
9. **Test Suite & Benchmark:** `doctest` unit tests (`mhpc_unit_tests`) exercising every module (with mocked `RpcLink` and mocked `SubprocessRunner`) + `nanobench` microbenchmark (`nanobench_rpc_codec`).

### 1.2 Explicitly Deferred to Later Phases

| Phase | Deferred Features |
|---|---|
| **Phase 2 — Streaming, Safe Cancel & Quotas** | `GET /mcp` SSE event stream & resource subscriptions (`slurm://job/{id}/status`); `slurm_cancel_job` restricted strictly to session-owned job IDs; `slurm_get_job_history` date-range queries; per-executor resource quotas (max nodes/GPUs/walltime/concurrent jobs); persisted JSON/TOML config for saved sandbox policies and `tailpeer::Server::set_allow_client` peer allowlists. |
| **Phase 3 — Debug Partition & Bulk Data/Software Transfer** | Dedicated `slurm_run_debug` helper offloading builds/tests onto a debug partition (`srun --partition=debug` wrapped in `bwrap`) instead of login nodes; high-throughput chunked streaming transfer over a dedicated tailpeer data port (or `tailpeer::services::files` SFTP integration) for multi-GB datasets and Nix/Apptainer software deployment. |
| **Phase 4 — Hardening & On-Node Probes** | Structured JSONL audit log; optional TLS/Unix-socket local HTTP listener; executor automatic reconnect with policy re-sync; on-node hardware probe (`lscpu`/`nvidia-smi`/`ibv_devinfo`) for NIC/topology fields not exposed by `scontrol`. |

---

## 2. Coding, Async & Architecture Standards

All code in `include/mhpc/` and `src/` MUST strictly follow `dojio/misc/CODE_GUIDELINES.md` and `dojio/misc/DOJIO_USAGE_GUIDELINE.md`:

- **C++20**, `-Wall -Wextra -Wpedantic -Werror=conversion -Wshadow -Wformat-security -fno-omit-frame-pointer -fwrapv`.
- **`#pragma once`** everywhere; no `using namespace`; `//` and `///` comments; `CamelCase` types; `snake_case` functions/variables; formatting enforced by `.clang-format` (LLVM style, 2-space indent, 120 cols, left pointer alignment).
- **MISRA rules:**
  - Always brace `if`/`else`/`for`/`while` bodies (Rule 9.3.1).
  - Explicit underlying type on every `enum class` (Rule 10.2.1).
  - `explicit` on every single-argument constructor and conversion operator (Rule 15.1.3).
  - Initialize all variables at declaration (Rule 11.6.1).
  - Never use `++`/`--` outside `for` loop headers (use `x += 1` / `x -= 1`).
- **Types & memory:**
  - Fixed-width integers (`std::int32_t`, `std::uint64_t`, `std::uint16_t`, ...) everywhere; `int`/`size_t`/`ssize_t` only at POSIX/C API boundaries and `main`, with explicit `static_cast`.
  - No multiple `bool` fields in structs: represent boolean flags as `std::bitset<N>` paired with `static constexpr std::uint64_t` flag indices.
  - No raw array pointers or C-style arrays; use `std::array`, `std::span`, `std::string_view`, `std::vector`.
  - No raw pointers passed/returned for optional values; use references or `std::optional`.
  - No `<iostream>` or `<fstream>`; use `<fmt/format.h>` and `dojio` I/O.
- **Error handling:** No exceptions for control flow. All fallible functions return `mhpc::Result<T>` (`tl::expected<T, MhpcError>`). All JSON parsing uses `simdjson` (`simdjson::dom::parser`) behind the non-throwing `mhpc::json_parse(...)` / `mhpc::Json` accessors in `src/mhpc/json_util.hpp`; `simdjson` error codes are mapped to `ErrorOpcode::ProtocolError`.
- **Dojio CPS discipline:**
  - **Rule #1:** Never capture references or `this` in any callback passed to `dojio::RingEngine::submit` or `tailpeer::TcpStream`. Pass state by value.
  - **Rule #2:** Use `dojio::SharedValue<T>` (single-threaded, non-atomic refcount) and `dojio::BoxPtr<T>` instead of `std::shared_ptr` for async state shared across callbacks.
  - **Rule #3:** Single `dojio::RingEngine` per process; never touch the engine from another thread.
  - **Rule #4:** Pass concrete typed lambdas to `dojio::RingEngine::submit`; use free functions with forward declarations for recursive read/write loops instead of `std::shared_ptr<std::function<...>>`.
  - **Rule #5:** Never block inside the `RingEngine` loop (all HTTP, tunnel, file, and subprocess I/O is asynchronous CPS).

---

## 3. Repository Layout

Mirrors `dojio` / `kiwaii` / `tailpeer` conventions:

```text
mcp-hpc/
├── .clang-format                         # Copied verbatim from dojio/.clang-format
├── .gitignore                            # Ignore build*/, .direnv/, result*, *.swp
├── AGENTS.md                             # Repo engineering rules (references misc/*)
├── CMakeLists.txt                        # Top-level CMake (reads version from mhpc.pc.in)
├── Taskfile.yml                          # format, check-format, nix-format, nix-sanitizer-*
├── mhpc.pc.in                            # pkg-config metadata & single source of truth for VERSION
├── default.nix                           # Non-flake entry point (union of nixpkgs + mhpc targets + devShell)
├── dependencies.nix                      # Pinned nixpkgs + dojio/kiwaii/tailpeer resolution
├── flake.nix                             # Flake entry point (.#mhpc, .#tests, .#format, .#formatCheck, sanitizers)
├── package.nix                           # Parameterized Nix build recipe (no URLs/versions)
├── external/
│   └── CMakeLists.txt                    # External pkg-config discovery + FetchContent embedded deps
├── instructions/
│   ├── design-doc.md                     # Authoritative design doc
│   └── implementation-proposal.md        # This document
├── misc/
│   ├── CODE_GUIDELINES.md                # Copied from dojio/misc/CODE_GUIDELINES.md
│   ├── DOJIO_USAGE_GUIDELINE.md          # Copied from dojio/misc/DOJIO_USAGE_GUIDELINE.md
│   └── PACKAGING_GUIDELINES.md           # Copied from dojio/misc/PACKAGING_GUIDELINES.md
├── scripts/
│   └── run-sanitizer.sh                  # ASan / UBSan build+ctest runner (modeled on dojio)
├── include/mhpc/
│   ├── version.hpp                       # mhpc::version() -> (major, minor, patch)
│   ├── error.hpp                         # ErrorOpcode, MhpcError, Result<T>, make_error()
│   ├── log.hpp                           # Structured libfmt logging to stderr with level filter
│   ├── crypto_token.hpp                  # CSPRNG token gen (libsodium) + constant-time verify
│   ├── sandbox.hpp                       # SandboxPolicy, MountRule, PathJail, BwrapBuilder
│   ├── slurm_types.hpp                   # PartitionInfo, NodeInfo, NodeHardware, JobInfo, JobSubmitSpec
│   ├── slurm_parser.hpp                  # Pure parsers for sinfo/squeue/scontrol/sbatch/sacct + argv builder
│   ├── rpc_protocol.hpp                  # Wire framing (u32 len + JSON), RpcRequest/Response/Notification, method constants
│   ├── rpc_session.hpp                   # Abstract RpcLink + TailpeerRpcLink + RpcMux (async request/response mux)
│   ├── mcp_protocol.hpp                  # MCP JSON-RPC 2.0 types, session store, tool registry & schemas
│   ├── executor_registry.hpp             # Server-side registry of connected executors, cached summaries, policies
│   ├── web_gui.hpp                       # HTML escaper, HTMX view renderers, route handler for WebGUI
│   ├── http_frontend.hpp                 # kiwaii::http::HttpServer wiring (/mcp + WebGUI + auth middleware)
│   ├── server_app.hpp                    # mhpc serve orchestrator (RingEngine + tailpeer::Server + HttpFrontend)
│   ├── subprocess.hpp                    # Non-blocking SubprocessRunner (posix_spawn + pipe + dojio) + mock interface
│   ├── sandbox_fs.hpp                    # Async dojio sandboxed list/read/write/mkdir/log-tail operations
│   └── executor_app.hpp                  # mhpc executor orchestrator (RingEngine + tailpeer::Client + RPC handlers)
└── src/
    ├── CMakeLists.txt                    # libmhpc (STATIC), mhpc (EXE), unit tests, benchmarks
    ├── mhpc/
    │   ├── version_config.hpp.in         # Configured version macros
    │   ├── version.cpp                   # mhpc::version() implementation
    │   ├── error.cpp                     # ErrorOpcode stringification & MhpcError helpers
    │   ├── log.cpp                       # Thread-safe/stderr libfmt logger
    │   ├── json_util.hpp                 # simdjson-backed non-throwing JSON parse + internal Json value/serializer
    │   ├── crypto_token.cpp              # libsodium randombytes_buf + hex/base64url + sodium_memcmp
    │   ├── sandbox.cpp                   # PathJail (realpath/O_NOFOLLOW/prefix) + BwrapBuilder argv generator
    │   ├── slurm_parser.cpp              # Pure Slurm CLI output parsers + safe sbatch argv validation/builder
    │   ├── rpc_protocol.cpp              # Frame encode/decode (length-prefixed, max 16 MiB) + JSON codecs
    │   ├── rpc_session.cpp               # TailpeerRpcLink + RpcMux async framing/correlation/timeouts
    │   ├── mcp_protocol.cpp              # MCP session lifecycle, JSON-RPC 2.0 dispatch, 13 tool definitions/handlers
    │   ├── executor_registry.cpp         # ExecutorEntry storage, policy updates, disconnect fanout
    │   ├── web_assets.hpp                # Embedded minimal CSS + vendored HTMX 2.0.4 minified payload (or fallback)
    │   ├── web_gui.cpp                   # Server-rendered HTML/HTMX views, cookie auth, multipart upload handler
    │   ├── http_frontend.cpp             # kiwaii::http::HttpServer AsyncRequestHandler router (/mcp + /ui/* + /assets/*)
    │   ├── server_app.cpp                # tailpeer::Server bootstrap, incoming stream accept, lifecycle
    │   ├── subprocess.cpp                # posix_spawn + pipe2 + dojio::read/write + Timer + WNOHANG reap
    │   ├── sandbox_fs.cpp                # dojio::open_dir/read_dir/open_at/pread/pwrite/mkdir_at under PathJail
    │   ├── executor_app.cpp              # tailpeer::Client dial, executor.hello, Slurm + SandboxFs RPC dispatch
    │   └── main.cpp                      # cxxopts CLI parser for `mhpc serve` and `mhpc executor`
    ├── tests/
    │   ├── entry_point_unit_test.cpp     # doctest main
    │   ├── mock_rpc_link.hpp             # In-memory bidirectional RpcLink pair for hermetic tests
    │   ├── mock_subprocess.hpp           # Deterministic canned-output SubprocessRunner for Slurm/bwrap tests
    │   ├── test_crypto_token.cpp         # Token entropy, format, constant-time compare
    │   ├── test_sandbox.cpp              # PathJail traversal/symlink/ro/rw/deny + BwrapBuilder exact argv tests
    │   ├── test_slurm_parser.cpp         # sinfo/squeue/scontrol/sbatch/sacct parsing + injection rejection
    │   ├── test_rpc.cpp                  # Frame split/coalesce, oversized frame reject, RpcMux correlation & timeout
    │   ├── test_sandbox_fs.cpp           # Async dojio SandboxFs list/read/write/mkdir/logs on temp dir
    │   ├── test_mcp.cpp                  # MCP initialize/session/tools/list/tools/call end-to-end over MockRpcLink
    │   ├── test_web_gui.cpp              # Login cookie, auth 401/303, HTMX fragments, sandbox edit, file upload
    │   └── test_http_integration.cpp     # Live loopback kiwaii::http::HttpServer + HttpClient MCP & GUI test
    └── benches/
        └── nanobench_rpc_codec.cpp       # Microbenchmarks for RPC frame encode/decode & sinfo/squeue parsing
```

---

## 4. CMake & Dependency Resolution

Follows `misc/PACKAGING_GUIDELINES.md` Step#1–Step#4 strictly:

| Dependency | Guideline Classification | Resolution Mechanism | Rationale |
|---|---|---|---|
| `dojio` | **External** | `pkg_check_modules(dojio)` → `find_package` → header/lib | Transitive in public API (`dojio/ring_engine.hpp`), framework, built by own Nix flake. |
| `kiwaii` | **External** | `pkg_check_modules(kiwaii)` → `find_package` → header/lib | HTTP framework, built by own Nix flake. |
| `tailpeer` | **External** | `pkg_check_modules(tailpeer)` → `find_package` → header/lib | Tunnel framework, built by own Nix flake. |
| `fmt` | **External** | `pkg_check_modules(fmt)` → `find_package(fmt)` → header/lib | Used across `libmhpc`, matches `tailpeer`. |
| `tl-expected` | **External** | `find_package(tl-expected)` → header `tl/expected.hpp` | Transitive in public API (`mhpc::Result<T>`). |
| `libsodium`, `openssl`, `zlib`, `Threads` | **External** | `pkg_check_modules` / `find_package` | Required for CSPRNG/constant-time compare and static archive linkage of `kiwaii` & `tailpeer`. |
| `cxxopts` | **Embedded** | `FetchContent` (`v3.2.1`) | Step#3–4: CLI-only small header-only library. Nix passes `FETCHCONTENT_SOURCE_DIR_CXXOPTS=${cxxopts.src}`. |
| `simdjson` | **External** | `pkg_check_modules(simdjson)` → `find_package` → header/lib | Used across `libmhpc` for all JSON/JSON-RPC parsing (MCP + executor RPC). Provided by nixpkgs; the dev output ships `simdjson.pc`. |
| `doctest` | **Embedded** | `FetchContent` (`v2.4.12`) | Step#2: Test-only. Nix passes `FETCHCONTENT_SOURCE_DIR_DOCTEST=${doctest.src}`. |
| `nanobench` | **Embedded** | `FetchContent` (`v4.3.11`) | Step#2: Benchmark-only. Nix passes `FETCHCONTENT_SOURCE_DIR_NANOBENCH=${nanobench.src}`. |

### 4.1 CMake Targets & Options

- **Top-level `CMakeLists.txt`:**
  - Reads `MHPC_VERSION` from `mhpc.pc.in` (single source of truth, starting at `0.1.0`).
  - Options: `MHPC_LTO` (`ON`), `MHPC_SANITIZER_ADDRESS` (`OFF`), `MHPC_SANITIZER_UNDEFINED` (`OFF`), `MHPC_BUILD_TESTS` (`ON`), `MHPC_BUILD_BENCHES` (`ON`).
  - Mirrors `tailpeer/CMakeLists.txt` GCC LTO wrapper handling (`gcc-ar` / `gcc-ranlib` + `-flto` in both compile and link flags when `MHPC_LTO=ON` and no sanitizer is enabled).
- **`external/CMakeLists.txt`:**
  - Implements `mhpc_find_external(...)` (identical 3-step fallback to `tailpeer_find_external`: `pkg-config` → `find_package` → `find_path`/`find_library`).
  - Defines composite `INTERFACE` target `mhpc_deps` linking: `mhpc_ext::tailpeer`, `mhpc_ext::kiwaii`, `mhpc_ext::dojio`, `mhpc_ext::fmt`, `mhpc_ext::tl_expected`, `mhpc_ext::sodium`, `mhpc_ext::openssl`, `mhpc_ext::zlib`, `Threads::Threads`. (Explicitly listing transitive static-archive libs avoids missing symbols since `tailpeer.pc` omits `-lsodium` and plain `pkg-config --libs` omits `Requires.private`.)
  - Reads `ENV{FETCHCONTENT_SOURCE_DIR_<NAME>}` for `CXXOPTS`, `DOCTEST`, `NANOBENCH` before `FetchContent_Declare` / `FetchContent_MakeAvailable`, with `CXXOPTS_BUILD_EXAMPLES OFF`, `CXXOPTS_BUILD_TESTS OFF`, `CXXOPTS_ENABLE_INSTALL OFF`, `DOCTEST_NO_INSTALL ON`.
- **`src/CMakeLists.txt`:**
  - `mhpc_lib` (`STATIC`, `OUTPUT_NAME mhpc`, produces `libmhpc.a`): all library sources except `main.cpp`. Public include `include/`, private `src/mhpc/` + `${CMAKE_BINARY_DIR}/generated`, links `PUBLIC mhpc_ext::tl_expected mhpc_ext::dojio mhpc_ext::tailpeer mhpc_ext::kiwaii mhpc_ext::simdjson` and `PRIVATE mhpc_deps`.
  - `mhpc` (`EXECUTABLE`): `src/mhpc/main.cpp`, links `mhpc_lib cxxopts::cxxopts mhpc_deps`.
  - `mhpc_unit_tests` (`EXECUTABLE`, registered via `add_test(NAME mhpc_unit_tests COMMAND mhpc_unit_tests)`): links `mhpc_lib doctest::doctest mhpc_deps`.
  - `nanobench_rpc_codec` (`EXECUTABLE`): links `mhpc_lib nanobench::nanobench mhpc_deps`.
  - Install rules: `mhpc` → `bin/mhpc`, `mhpc_lib` → `lib/libmhpc.a`, `include/mhpc/` → `include/mhpc/`, `mhpc.pc` → `lib/pkgconfig/mhpc.pc`.

---

## 5. Nix Packaging

Conforms exactly to `misc/PACKAGING_GUIDELINES.md`:

- **`package.nix`:** Pure build recipe parameterized on `{ lib, stdenv, cmake, ninja, pkg-config, clang-tools, dojio, kiwaii, tailpeer, fmt, tl-expected, openssl, zlib, libsodium, bubblewrap, simdjson, cxxopts, doctest, nanobench, mhpc_lto ? true, mhpc_sanitizer_address ? false, mhpc_sanitizer_undefined ? false }`.
  - Contains **zero** repository URLs or dependency versions.
  - Passes `FETCHCONTENT_SOURCE_DIR_{CXXOPTS,DOCTEST,NANOBENCH}` + `FETCHCONTENT_FULLY_DISCONNECTED=ON`.
  - Sets `dontStrip = mhpc_lto;` (preserves GCC LTO archive index).
  - Exposes `{ mhpc, tests, format, formatCheck }`. (`tests` enables `doCheck = true` and runs `ctest --output-on-failure`.)
  - Runtime `bubblewrap` is included in `devShell` (and `mhpc` can find `bwrap` in `PATH` or via `--bwrap-path`).
- **`dependencies.nix`:**
  - Default pinned `nixpkgs` (`d9479961b0aad699cf4ab2f6b5b4d8751dabeaea`, matching `tailpeer/dependencies.nix`) with `config.allowUnfreePredicate = pkg: (pkg.pname or "") == "dojio";` (BSL-1.0 classification).
  - Accepts optional `{ nixpkgs ? ..., system ? builtins.currentSystem, pkgs ? ..., dojio ? null, kiwaii ? null, tailpeer ? null }`.
  - Only adds `dojio`, `kiwaii`, `tailpeer` to `extra_deps` when not already present in `pkgs` (or explicitly overridden by caller/flake).
- **`default.nix`:**
  - Accepts optional `{ nixpkgs ? null, system ? builtins.currentSystem, pkgs ? null, dojio ? null, kiwaii ? null, tailpeer ? null }`.
  - Imports `dependencies.nix`, calls `deps_pkgs.callPackage ./package.nix dependencies.extra_deps`, defines `devShell` (`inputsFrom = [ targets.mhpc ]`, `packages = [ git clang-tools bubblewrap ]`, exports `FETCHCONTENT_SOURCE_DIR_*`), and returns `deps_pkgs // targets // { inherit devShell; shell = devShell; }` (inheritance union).
- **`flake.nix`:**
  - Inputs:
    - `nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";`
    - `dojio = { url = "github:radiostreams/dojio/cbf4af2a45a36a8b5e6c9bef021bc1eaf8c171e6"; inputs.nixpkgs.follows = "nixpkgs"; };`
    - `kiwaii = { url = "github:adevress/kiwaii/packaging"; inputs.nixpkgs.follows = "nixpkgs"; inputs.dojio.follows = "dojio"; };`
    - `tailpeer = { url = "path:/home/devresse/workspace/tailpeer"; inputs.nixpkgs.follows = "nixpkgs"; inputs.dojio.follows = "dojio"; inputs.kiwaii.follows = "kiwaii"; };`
      *(Note: switch `tailpeer.url` to `github:adevress/tailpeer/<rev>` once commits `16f2bc2..7002389` are pushed upstream; using the local path today guarantees matching `dojio`/`kiwaii` flake inputs and instant reuse of the cached `/nix/store` derivations.)*
  - Outputs for `x86_64-linux` and `aarch64-linux`:
    - `packages`: `mhpc`, `default = mhpc`, `tests`, `format`, `formatCheck`, `mhpc-address-sanitizer`, `mhpc-undefined-sanitizer` (using `llvmPackages.stdenv` + `mhpc_lto = false` and clang/non-LTO deps where applicable, or GCC sanitizer builds when linking GCC-built archives).
    - `checks`: `{ inherit tests formatCheck; }`.
    - `devShells.default`: `devShell`.

---

## 6. Server ↔ Executor Tunnel & RPC Protocol

### 6.1 Tailpeer Topology & Verified API Usage

- **Tunnel Port:** `inline constexpr std::uint16_t k_rpc_tunnel_port = 4201;`
- **Server (`mhpc serve`):**
  1. `tailpeer::ServerOptions opts{};` (`region_id`, optional `derp_map_url`, `served_tcp_ports = {PortRange{4201, 4201}}`, optional `region` + `allow_plaintext_relay` for tests).
  2. `auto srv = tailpeer::Server::create(ring, std::move(opts));`
  3. `srv->set_on_tcp([state](dojio::RingEngine& r, std::uint16_t port, tailpeer::TcpStream stream) { ... });` — rejects ports != `4201` (`stream.close()`), otherwise wraps `stream` in a `TailpeerRpcLink` and attaches an `RpcMux` keyed by `stream.peer_key().to_string()`.
  4. `srv->start([state](dojio::RingEngine& r, tailpeer::Result<tailpeer::Addr> addr) { ... });` — prints the `tc...` address to `stdout` and makes it visible in the WebGUI so the operator can launch `mhpc executor --server <tc...>`.
  5. Note: `tailpeer::Server::disconnect_client(const tailpeer::NodePublic&)` is exposed to the WebGUI "Disconnect" action.
- **Executor (`mhpc executor`):**
  1. Parses `--server <tc-addr>` via `tailpeer::parse_addr(...)` upfront (fail fast before touching the network).
  2. `tailpeer::ClientOptions opts{}; opts.server = tailpeer::Addr{addr_str};`
  3. `auto cli = tailpeer::Client::create(ring, std::move(opts));`
  4. Calls `cli->dial_tcp_port(k_rpc_tunnel_port, [state](dojio::RingEngine& r, tailpeer::Result<tailpeer::TcpStream> stream) { ... });`.
  5. Wraps the `TcpStream` in `TailpeerRpcLink` + `RpcMux` and immediately sends `executor.hello`.

Security boundary: Possession of the `tc...` address authenticates the executor to the server via tailpeer's end-to-end ChaCha20-Poly1305 PSK AEAD + X25519 node identity. Every connected executor has a stable, unforgeable identity derived from `stream.peer_key()` (`NodePublic`).

### 6.2 Wire Framing

All RPC messages flow over a single persistent full-duplex `tailpeer::TcpStream` per executor, framed as:

```text
+---------------------------+----------------------------------------+
| length: uint32 (big-end)  | payload: UTF-8 JSON bytes [length]     |
+---------------------------+----------------------------------------+
```

- `k_rpc_protocol_version = 1U`.
- `k_max_rpc_frame_bytes = 16U * 1024U * 1024U` (16 MiB; protects against OOM from corrupt frames). Receiving `length == 0` or `length > k_max_rpc_frame_bytes` closes the link with `ErrorOpcode::ProtocolError`.
- Write serialization: `RpcMux` maintains a FIFO outbound `std::deque<std::vector<std::byte>>` with at most **one** `TcpStream::write` in flight at a time (prevents interleaved frames).
- Read loop: Continuous `TcpStream::read` (16 KiB recycled buffer) appending to a byte ring/vector and extracting all complete frames before re-arming read. Uses a free function (`start_read_loop(dojio::SharedValue<MuxState>)`) to satisfy Dojio Rules #1, #2, #4.

### 6.3 RPC Message Envelopes & Correlation

Every JSON payload carries `"v": 1`, `"kind"`, and `"id"` (`std::uint64_t`, monotonic per sender, `0` for notifications):

- **Request:** `{"v":1,"kind":"req","id":42,"method":"slurm.list_partitions","params":{...}}`
- **Response (ok):** `{"v":1,"kind":"res","id":42,"ok":true,"result":{...}}`
- **Response (error):** `{"v":1,"kind":"res","id":42,"ok":false,"error":{"code":"permission_denied","message":"..."}}`
- **Notification:** `{"v":1,"kind":"note","id":0,"method":"executor.heartbeat","params":{...}}`

Pending requests live in `std::unordered_map<std::uint64_t, PendingCall>` on `RpcMux`, each paired with a `dojio::Timer` (default 30s; 60s for `slurm.submit_job`). On disconnect/EOF, all pending callbacks immediately fail with `ErrorOpcode::Disconnected`.

### 6.4 RPC Methods (Milestone 1)

| Direction | Method | Purpose |
|---|---|---|
| Executor → Server | `executor.hello` | Handshake on connect: `{protocol_version, name, hostname, username, arch, slurm_available, slurm_version, bwrap_available, bwrap_version, default_policy}`. Server replies `{executor_id, accepted: true, policy}` (server may push a configured policy immediately). |
| Bidirectional | `executor.ping` | Liveness check (`{ts_ms}` → `{ts_ms}`). |
| Server → Executor | `sandbox.get_policy` | Returns active `SandboxPolicy`. |
| Server → Executor | `sandbox.set_policy` | Validates & installs new `SandboxPolicy` on executor; returns normalized policy + preview `bwrap` argv. |
| Server → Executor | `slurm.overview` | Cluster summary (partitions, node counts, occupancy, active user jobs). |
| Server → Executor | `slurm.list_partitions` | Detailed partition/queue list. |
| Server → Executor | `slurm.list_nodes` | Node list with states, CPUs, memory, GRES. |
| Server → Executor | `slurm.get_node_hardware` | Detailed hardware for `{node_name}`. |
| Server → Executor | `slurm.submit_job` | Submit job with `JobSubmitSpec`; returns `{job_id, cluster, raw_output}`. |
| Server → Executor | `slurm.list_jobs` | Active jobs (`{all_users?: bool, partition?: string}`). |
| Server → Executor | `slurm.get_job` | Detailed status for `{job_id}`. |
| Server → Executor | `slurm.get_job_logs` | Read job stdout/stderr (`{job_id, stream: "stdout"|"stderr", tail_lines?, offset_bytes?, max_bytes?}`) bounded by `PathJail`. |
| Server → Executor | `fs.list` | List directory entries (`{path, bypass_sandbox?: bool}` — `bypass_sandbox` is ONLY allowed from authenticated WebGUI admin requests, **never** from MCP!). |
| Server → Executor | `fs.read` | Read file bytes (`{path, offset, max_bytes, encoding: "utf8"|"base64", bypass_sandbox?: bool}`). |
| Server → Executor | `fs.write` | Write file bytes (`{path, content, encoding: "utf8"|"base64", create_parents?: bool, bypass_sandbox?: bool}`). |
| Server → Executor | `fs.mkdir` | Create directory (`{path, bypass_sandbox?: bool}`). |

*(Design note on `bypass_sandbox`: In `design-doc.md`, the WebGUI is operated by the human cluster owner to browse remote files, transfer files, and pick directories to include in the sandbox, whereas MCP agents are strictly confined inside the sandbox. The server sets `bypass_sandbox: false` unconditionally on ALL MCP calls and allows `bypass_sandbox: true` only on authenticated WebGUI file browser routes; optionally `--strict-sandbox` on `mhpc executor` can disable `bypass_sandbox` even for the GUI.)*

### 6.5 Transport Abstraction (`RpcLink`)

```cpp
namespace mhpc {

class RpcLink {
public:
  virtual ~RpcLink() = default;
  virtual void read_chunk(dojio::RingEngine& ring, std::uint64_t max_bytes,
                          std::function<void(dojio::RingEngine&, Result<std::vector<std::byte>>)> cb) = 0;
  virtual void write_chunk(dojio::RingEngine& ring, std::vector<std::byte> data,
                           std::function<void(dojio::RingEngine&, Result<std::uint64_t>)> cb) = 0;
  virtual void close() = 0;
  [[nodiscard]] virtual std::string peer_id() const = 0;
};

} // namespace mhpc
```

- `TailpeerRpcLink` adapts `tailpeer::TcpStream` (`read`, `write`, `close`, `peer_key().to_string()`).
- `MockRpcLink` connects two in-memory queues on the same `dojio::RingEngine` so full server + executor + MCP + WebGUI tests run hermetically in milliseconds.

---

## 7. MCP Layer (Streamable-HTTP)

### 7.1 HTTP Endpoint & Session Model

Served on the same `kiwaii::http::HttpServer` port as the WebGUI (`--bind 127.0.0.1 --port 8080` by default):

- **Endpoint:** `/mcp`
- **Authentication:** Every `/mcp` request MUST include `Authorization: Bearer <mcp_token>`, verified in constant time via `crypto_token::equals(...)`. Missing/invalid token → `401 Unauthorized` with `WWW-Authenticate: Bearer realm="mhpc-mcp"` and JSON error body.
- **`POST /mcp`:**
  - Requires `Content-Type: application/json` (allowing charset suffix).
  - Parses JSON-RPC 2.0 object (`jsonrpc == "2.0"`, `method`, optional `id`, optional `params`). Parse failure → JSON-RPC `-32700`; invalid request → `-32600`; unknown method → `-32601`; invalid params → `-32602`.
  - **`initialize`:** Negotiates `protocolVersion` (supports `"2025-03-26"` and `"2024-11-05"`, responds with `"2025-03-26"`), generates a fresh CSPRNG `Mcp-Session-Id` (32 hex chars), stores session in `McpSessionStore` (LRU-bounded to 128 sessions), returns `Mcp-Session-Id` response header + `{protocolVersion, capabilities: {tools: {listChanged: false}}, serverInfo: {name: "mhpc", version: "0.1.0"}}`.
  - **All non-`initialize` methods:** Require valid `Mcp-Session-Id` header (missing → `400 Bad Request`; unknown/expired → `404 Not Found`).
  - **`notifications/initialized`:** Returns `202 Accepted` with empty body.
  - **`ping`:** Returns `{"jsonrpc":"2.0","id":<id>,"result":{}}`.
  - **`tools/list`:** Returns `{tools: [...]}` with all 13 tool definitions and JSON schemas.
  - **`tools/call`:** Dispatches asynchronously via `RpcMux` to the selected executor (if `executor_id` is omitted and exactly 1 executor is connected, defaults to that executor; if 0 or >1 connected and omitted, returns structured `isError: true` guiding the agent to call `cluster_list_executors`). Tool execution errors return HTTP `200` with MCP `result: {isError: true, content: [{type: "text", text: "..."}]}`; protocol errors return JSON-RPC `error`.
- **`DELETE /mcp`:** Validates Bearer token + `Mcp-Session-Id`, removes session, returns `204 No Content`.
- **`GET /mcp`:** Validates Bearer token; returns `405 Method Not Allowed` (`Allow: POST, DELETE`) in Milestone 1 (SSE stream deferred to Phase 2).

### 7.2 MCP Tool Surface (13 Tools)

Every tool output returns `{content: [{type: "text", text: <pretty JSON>}], isError: false}` (and `structuredContent` mirroring the parsed JSON object per MCP 2025-03-26).

| # | Tool Name | Input JSON Schema (key fields) | Output Contract |
|---|---|---|---|
| 1 | `cluster_list_executors` | `{}` | `{executors: [{executor_id, name, hostname, username, slurm_available, slurm_version, bwrap_available, connected_since_ms}]}` |
| 2 | `slurm_get_cluster_overview` | `{executor_id?: string}` | `{executor_id, slurm_version, partitions: [...], total_nodes, idle_nodes, allocated_nodes, my_running_jobs, my_pending_jobs}` |
| 3 | `slurm_list_partitions` | `{executor_id?: string}` | `{partitions: [{name, state, is_default, time_limit, default_time, nodes_total, nodes_allocated, nodes_idle, nodes_other, cpus_allocated, cpus_idle, cpus_total, max_mem_per_node, gres}]}` |
| 4 | `slurm_list_nodes` | `{executor_id?: string, partition?: string, state?: string}` | `{nodes: [{name, partition, state, cpus_total, cpus_allocated, cpus_idle, memory_mb, alloc_mem_mb, gres, gres_used, features}]}` |
| 5 | `slurm_get_node_hardware` | `{executor_id?: string, node_name: string}` *(req: `node_name`)* | `{node_name, arch, os, sockets, cores_per_socket, threads_per_core, cpus_total, cpus_alloc, memory_mb, free_mem_mb, gpus: [{type, count}], gres, cfg_tres, alloc_tres, nics: [string], features: [string], state, partitions: [string]}` |
| 6 | `slurm_submit_job` | `{executor_id?: string, script: string, name?: string, ntasks?: int (-n), nodes?: int (-N), exclusive?: bool (--exclusive), partition?: string (-p), qos?: string (-q), account?: string (-A), cpus_per_task?: int (-c), mem?: string (--mem), gres?: string (--gres), time_limit?: string (-t), working_dir?: string (-D), output_path?: string (-o), error_path?: string (-e), sandbox_wrap?: bool}` *(req: `script`)* | `{job_id, cluster, working_dir, output_path, error_path, sandbox_wrapped}` |
| 7 | `slurm_list_jobs` | `{executor_id?: string, all_users?: bool, partition?: string}` | `{jobs: [{job_id, name, partition, state, user, account, qos, nodes, ntasks, cpus, time_used, time_limit, reason, work_dir, stdout_path, stderr_path}]}` |
| 8 | `slurm_get_job` | `{executor_id?: string, job_id: string}` *(req: `job_id`)* | `{job_id, name, state, state_reason, exit_code, partition, account, qos, nodes, ntasks, cpus, submit_time, start_time, end_time, work_dir, stdout_path, stderr_path, source: "scontrol"|"sacct"}` |
| 9 | `slurm_get_job_logs` | `{executor_id?: string, job_id: string, stream?: "stdout"|"stderr", tail_lines?: int, offset_bytes?: int, max_bytes?: int}` *(req: `job_id`, default `stream="stdout"`, `max_bytes=65536` capped at `1048576`)* | `{job_id, stream, path, content, bytes_returned, total_bytes, truncated, next_offset}` |
| 10 | `sandbox_get_policy` | `{executor_id?: string}` | `{working_dir, mounts: [{path, mode}], allow_network, unshare: [string], mount_system_ro, env_allowlist: [string]}` |
| 11 | `sandbox_fs_list` | `{executor_id?: string, path?: string}` *(default: `working_dir`)* | `{path, entries: [{name, type: "file"|"dir"|"symlink"|"other", size, mode_octal, mtime_sec}]}` |
| 12 | `sandbox_fs_read` | `{executor_id?: string, path: string, offset_bytes?: int, max_bytes?: int}` *(req: `path`, default `max_bytes=65536` capped at `1048576`)* | `{path, content, bytes_returned, total_bytes, truncated, next_offset}` |
| 13 | `sandbox_fs_write` | `{executor_id?: string, path: string, content: string, create_parents?: bool}` *(req: `path`, `content`)* | `{path, bytes_written}` |

---

## 8. Slurm CLI Integration (Executor)

### 8.1 Non-Blocking `SubprocessRunner`

To obey Dojio Rule #5 (never block `RingEngine`), `SubprocessRunner` executes child processes asynchronously:

1. Create `stdout` and `stderr` pipes (and `stdin` pipe when `stdin_data` is non-empty) via `pipe2(fds, O_CLOEXEC)`. Set parent ends `O_NONBLOCK` only if needed; `dojio::read` on pipe FDs runs asynchronously via `io_uring` (`IORING_OP_READ`).
2. Spawn child with `posix_spawn` + `posix_spawn_file_actions_t` (redirecting stdin/stdout/stderr, closing unused ends) and `posix_spawnattr_t` (`POSIX_SPAWN_SETSIGDEF`). **Never invokes `/bin/sh`**.
3. If `stdin_data` is provided, submit async `dojio::write` loop on stdin write-end, then `dojio::close` so the child receives EOF (used by `sbatch` to read the job script safely without temp files!).
4. Run concurrent `dojio::read` loops on stdout and stderr pipes until both return `size == 0` (EOF) or exceed `max_output_bytes` (default 4 MiB, truncating safely).
5. Arm a `dojio::Timer` for `timeout` (default 15s for queries, 30s for `sbatch`). On expiry, send `SIGKILL` to child PID and fail with `ErrorOpcode::Timeout`.
6. Once both stdout and stderr hit EOF, reap via `waitpid(pid, &status, WNOHANG)`. If `waitpid` returns `0` (child closed stdio before exiting), schedule a 10 ms `dojio::Timer` re-check until reaped or timeout fires.
7. Abstract interface `ISubprocessRunner` allows `MockSubprocessRunner` in unit tests to inject canned stdout/stderr/exit codes directly on the `RingEngine`.

### 8.2 Detection, Invocations & Safe Argv Construction

- **Detection (`SlurmCli::detect`):** Checks `sinfo`, `squeue`, `scontrol`, `sbatch`, `sacct` in `PATH` (`access(..., X_OK)`), runs `sinfo --version` → parses `slurm X.Y.Z`.
- **Input validation (anti-injection):**
  - Identifiers (`partition`, `qos`, `account`, `node_name`, `job_name`): non-empty, length ≤ 128, must NOT start with `-`, characters restricted to `[A-Za-z0-9_.:@/-]` (no whitespace, NUL, or control chars; `node_name` further restricted to `[A-Za-z0-9_.-]`).
  - `job_id`: matches `^[0-9]+(_[0-9]+)?$`.
  - `mem`: matches `^[0-9]+[KMGTP]?$`.
  - `time_limit`: matches `^([0-9]+-)?[0-9]+(:[0-9]{1,2}){0,2}$`.
  - `gres`: matches `^[A-Za-z0-9_:,-]+$`.
  - Paths (`working_dir`, `output_path`, `error_path`): validated through `PathJail::validate_write(...)` (defaults injected under `policy.working_dir` when omitted).
- **Exact CLI Commands & Parsers:**
  - **Partitions:** `sinfo --noheader --Format=PartitionName:|,Available:|,Time:|,Nodes:|,NodeAIOT:|,CPUsState:|,DefaultTime:|,MaxMemPerNode:|,Gres:|`
    - Note trailing `*` on `PartitionName` sets `is_default = true` and strips `*`. `NodeAIOT` (`A/I/O/T`) and `CPUsState` (`A/I/O/T`) split into fixed-width `std::uint64_t` counters.
  - **Nodes:** `sinfo --noheader --Node --Format=NodeHost:|,PartitionName:|,StateLong:|,CPUs:|,CPUsState:|,Memory:|,AllocMem:|,Gres:|,GresUsed:|,Features:|`
  - **Node Hardware:** `scontrol show node --oneliner <node_name>`
    - Parses whitespace-separated `Key=Value` tokens (respecting quoted values if present). Extracts `Arch`, `OS`, `Sockets`, `CoresPerSocket`, `ThreadsPerCore`, `CPUTot`, `CPUAlloc`, `RealMemory`, `AllocMem`, `FreeMem`, `Gres` (parsed into structured `{type, count}` GPUs), `CfgTRES`, `AllocTRES`, `AvailableFeatures`/`ActiveFeatures` (extracting NIC/interconnect hints such as `ib`, `roce`, `slingshot`, `100gbe`, `hdr`, `ndr`), `NodeAddr`, `State`, `Partitions`.
  - **Jobs:** `squeue --noheader [--me] [-p <partition>] --Format=JobID:|,Name:|,Partition:|,State:|,UserName:|,Account:|,QOS:|,NumNodes:|,NumTasks:|,NumCPUs:|,TimeUsed:|,TimeLimit:|,Reason:|,WorkDir:|,StdOut:|,StdErr:|`
  - **Job Detail:** `scontrol show job --oneliner <job_id>`; if non-zero exit (job purged from active controller), falls back to `sacct --noheader --parsable2 --jobs=<job_id> --format=JobID,JobName,Partition,Account,QOS,State,ExitCode,Elapsed,Timelimit,NNodes,NCPUS,ReqMem,WorkDir,StdOut,StdErr` (selecting the top-level job row matching `<job_id>` without `.batch`/`.extern` suffix).
  - **Submit:** `sbatch --parsable` + validated flags (`-n`, `-N`, `--exclusive`, `-p`, `-q`, `-A`, `-J`, `-c`, `--mem=...`, `--gres=...`, `-t`, `-D`, `-o`, `-e`), script piped to stdin. Parses `<job_id>` or `<job_id>;<cluster>`.
  - **Error mapping:** Non-zero exit code → `ErrorOpcode::SlurmCommandFailed` with sanitized stderr text; missing binary → `ErrorOpcode::SlurmUnavailable`; bad user input → `ErrorOpcode::InvalidArgument`.

---

## 9. Sandbox Model (`PathJail` + `BwrapBuilder`)

### 9.1 Policy Data Structures

Strictly follows `CODE_GUIDELINES.md` (single `std::bitset`, no multiple `bool` fields):

```cpp
namespace mhpc {

enum class MountMode : std::uint8_t {
  Deny = 0,
  ReadOnly = 1,
  ReadWrite = 2,
};

struct MountRule {
  std::string path; // Canonical absolute path
  MountMode mode = MountMode::ReadOnly;
};

struct SandboxFlag {
  static constexpr std::uint64_t k_unshare_user = 0;
  static constexpr std::uint64_t k_unshare_pid = 1;
  static constexpr std::uint64_t k_unshare_ipc = 2;
  static constexpr std::uint64_t k_unshare_uts = 3;
  static constexpr std::uint64_t k_unshare_cgroup = 4;
  static constexpr std::uint64_t k_allow_network = 5;
  static constexpr std::uint64_t k_die_with_parent = 6;
  static constexpr std::uint64_t k_new_session = 7;
  static constexpr std::uint64_t k_clearenv = 8;
  static constexpr std::uint64_t k_mount_system_ro = 9;
  static constexpr std::uint64_t k_count = 10;
};

struct SandboxPolicy {
  std::string working_dir;
  std::vector<MountRule> mounts;
  std::vector<std::string> env_allowlist; // e.g. {"LANG", "LC_ALL"}
  std::bitset<SandboxFlag::k_count> flags{};

  [[nodiscard]] static SandboxPolicy make_default(std::string default_working_dir);
};

} // namespace mhpc
```

Default flags (`SandboxPolicy::make_default`):
- Enabled: `k_unshare_user`, `k_unshare_pid`, `k_unshare_ipc`, `k_unshare_uts`, `k_unshare_cgroup`, `k_die_with_parent`, `k_new_session`, `k_clearenv`, `k_mount_system_ro`.
- Disabled: `k_allow_network` (network denied by default!).
- Default mount: `{working_dir, MountMode::ReadWrite}` (when `--workdir` is supplied to `mhpc executor`, or an empty policy denying all MCP file access until the operator defines a sandbox in the WebGUI — safe-by-default!).

### 9.2 `PathJail` (Anti-Traversal & Anti-Symlink Enforcement)

Used by `SandboxFs`, `slurm_get_job_logs`, and `slurm_submit_job`:

1. Reject empty paths, embedded NUL bytes (`'\0'`), and control characters.
2. If input path is relative, resolve it against `policy.working_dir` (error if `working_dir` is empty).
3. Canonicalize:
   - **Read/list (`validate_read`):** Call `realpath(3)` on the full path. Fail with `NotFound` if missing or `PermissionDenied` if canonicalization fails.
   - **Write/create (`validate_write`):** Walk up parents until finding the deepest existing ancestor; `realpath(3)` that ancestor; verify every remaining path component is non-empty, not `.`, not `..`, and contains no `/`; join to form the canonical target path.
4. **Longest-prefix match** against canonicalized `policy.mounts`:
   - Rule `r` matches canonical path `p` iff `p == r.path` or (`r.path == "/"` or `p` starts with `r.path + "/"`).
   - Pick the matching rule with maximum `r.path.size()`.
   - `Deny` or no match → `ErrorOpcode::PermissionDenied`.
   - `validate_write` requires `MountMode::ReadWrite`; `validate_read` accepts `ReadOnly` or `ReadWrite`.
5. **Open hardening:** `SandboxFs` opens files with `O_NOFOLLOW | O_CLOEXEC` (preventing final-component symlink swap / TOCTOU races). Also rejects `MountRule{"/", MountMode::ReadWrite}` during policy validation.

### 9.3 Exact `bwrap` Argv Construction (`BwrapBuilder::build`)

Pure function `Result<std::vector<std::string>> build_bwrap_argv(const SandboxPolicy& policy, std::string_view bwrap_bin, std::span<const std::string> command)`:

1. Validate `policy.working_dir` is canonical, non-empty, and allowed (`ReadOnly` or `ReadWrite`) under `policy.mounts`, and `command` is non-empty.
2. Emit:
   - `bwrap_bin` (default `"bwrap"`)
   - If `k_die_with_parent`: `--die-with-parent`
   - If `k_new_session`: `--new-session`
   - Namespace flags:
     - `k_unshare_user` → `--unshare-user`
     - `k_unshare_pid` → `--unshare-pid`
     - `k_unshare_ipc` → `--unshare-ipc`
     - `k_unshare_uts` → `--unshare-uts`
     - `k_unshare_cgroup` → `--unshare-cgroup-try`
     - `k_allow_network` ? `--share-net` : `--unshare-net`
   - Environment isolation:
     - If `k_clearenv`: `--clearenv`, `--setenv PATH /usr/bin:/bin`, `--setenv HOME <working_dir>`, plus `--setenv <k> <v>` for each allowed key present in host env.
   - Base OS mounts (if `k_mount_system_ro`):
     - `--ro-bind /usr /usr`
     - `--ro-bind-try /bin /bin`
     - `--ro-bind-try /sbin /sbin`
     - `--ro-bind-try /lib /lib`
     - `--ro-bind-try /lib64 /lib64`
     - `--ro-bind-try /etc/alternatives /etc/alternatives`
     - `--ro-bind-try /nix /nix`
     - `--proc /proc`, `--dev /dev`, `--tmpfs /tmp`
   - Policy mounts sorted by ascending `path.size()` (so child overrides apply after parent mounts):
     - `ReadOnly` → `--ro-bind <p> <p>`
     - `ReadWrite` → `--bind <p> <p>`
     - `Deny` → `--tmpfs <p>` (masks a denied subdirectory inside an allowed parent; if target is a regular file on host, `--ro-bind /dev/null <p>`)
   - Working directory: `--chdir <policy.working_dir>`
   - End-of-options + payload: `--`, followed by every element of `command`.

When `slurm_submit_job` sets `sandbox_wrap: true`, the executor generates a wrapper script piped to `sbatch` that invokes the exact shell-quoted `bwrap` argv executing the user script via a heredoc/stdin inside the jail.

---

## 10. WebGUI (HTMX, Minimal JS)

Served by the same `kiwaii::http::HttpServer` instance as `/mcp`.

### 10.1 Minimal JS & Asset Policy
- **Zero JS build step, zero npm/React/SPA.**
- HTMX 2.x minified script embedded as a raw string literal in `src/mhpc/web_assets.hpp` and served at `GET /assets/htmx.min.js` (`Content-Type: application/javascript; charset=utf-8`, `Cache-Control: public, max-age=86400`), so the GUI works completely offline/air-gapped.
- Clean, lightweight dark/light CSS served inline (or at `GET /assets/style.css`).
- All HTML interpolated values pass through a strict `html_escape()` helper (`&`, `<`, `>`, `"`, `'`) to prevent XSS from untrusted Slurm job names, paths, or log lines.
- All state-changing forms use standard `POST` endpoints (`hx-post`) so core operations also degrade cleanly.

### 10.2 Authentication Flow
1. On `mhpc serve` startup, `mhpc` prints clearly to `stdout`:
   - HTTP URL (`http://127.0.0.1:8080/`)
   - **WebGUI Token:** `<64-hex-char CSPRNG token>`
   - **Tailpeer Executor Address:** `tc...` (once `tailpeer::Server::start` completes)
2. Unauthenticated `GET` to `/` or `/ui/*` redirects `303 See Other` → `/login` (or `401` for `HX-Request: true` with `HX-Redirect: /login`).
3. `POST /login` validates `token` with `crypto_token::equals(...)`; on success sets `Set-Cookie: mhpc_gui_session=<token>; HttpOnly; SameSite=Strict; Path=/` and redirects to `/`.
4. `POST /logout` clears the cookie (`Max-Age=0`) and redirects to `/login`.
5. API/script access also accepts `Authorization: Bearer <gui_token>`.

### 10.3 Routes & HTMX Interactions

| Method & Route | Purpose | HTMX Pattern |
|---|---|---|
| `GET /login`, `POST /login`, `POST /logout` | Operator WebGUI token login/logout | Standard form + cookie |
| `GET /assets/htmx.min.js`, `GET /assets/style.css` | Embedded HTMX & CSS | Static cached responses |
| `GET /` | Main dashboard: MCP token card (visible + "Rotate Token" button + MCP client JSON snippet), `mhpc executor --server <tc...>` command, connected executors list | `hx-get="/ui/executors" hx-trigger="load, every 3s"` |
| `POST /ui/mcp-token/rotate` | Rotates MCP Bearer token (invalidates old token immediately) | `hx-post` swaps MCP token card |
| `GET /ui/executors` | HTML table fragment of connected executors (name, host, Slurm/bwrap badges, link to detail, Disconnect button) | Polled every 3s |
| `POST /ui/executors/{id}/disconnect` | Disconnects an executor (`tailpeer::Server::disconnect_client`) | `hx-confirm` + refreshes table |
| `GET /ui/executors/{id}` | Executor detail shell with HTMX tabs: Resources, Files, Sandbox, Jobs | `hx-get` into `#tab-panel` |
| `GET /ui/executors/{id}/resources` | Partitions/queues occupancy table + Nodes table (click node to inspect hardware) | Tab fragment |
| `GET /ui/executors/{id}/nodes/{name}` | Hardware detail card (CPU/sockets/cores/threads, memory, GPUs, NICs, features) | Swaps into `#node-detail` |
| `GET /ui/executors/{id}/files?path=...` | Interactive remote file browser (breadcrumbs, parent dir, entries, download links, upload form, mkdir form) | `hx-get` navigation in `#tab-panel` |
| `GET /ui/executors/{id}/files/download?path=...` | Streams file download (`Content-Disposition: attachment`) | Direct browser download |
| `POST /ui/executors/{id}/files/upload` | Uploads file to remote dir (`kiwaii::http::parse_multipart_body` → `fs.write` RPC) | `hx-encoding="multipart/form-data"` refreshes dir listing |
| `POST /ui/executors/{id}/files/mkdir` | Creates remote directory (`fs.mkdir` RPC) | Refreshes dir listing |
| `GET /ui/executors/{id}/sandbox` | Sandbox policy editor: working dir, dynamic mount rows (`path` + `ro`/`rw`/`deny`), network checkbox, namespace unshare checkboxes (`user`, `pid`, `ipc`, `uts`, `cgroup`), live `bwrap` command preview | Form + `hx-get="/ui/sandbox-row"` to append mount rows |
| `GET /ui/sandbox-row` | Returns one blank mount row HTML fragment (`<tr>` with path input, mode select, remove button) | `hx-swap="beforeend"` |
| `POST /ui/executors/{id}/sandbox` | Parses form, pushes `sandbox.set_policy` RPC to executor, re-renders editor with saved status + updated `bwrap` preview | `hx-post` swaps `#tab-panel` |
| `GET /ui/executors/{id}/jobs` | Active Slurm jobs table with "Logs" button per job | Tab fragment |
| `GET /ui/executors/{id}/jobs/{job_id}/logs?stream=stdout\|stderr` | Displays tailed job stdout/stderr inside `<pre>` | Swaps into `#job-log-panel` |

---

## 11. CLI Options (`cxxopts`), Error Model & Logging

### 11.1 CLI Interface

```text
mhpc serve [options]
  --bind <ipv4>             HTTP bind IPv4 address (default: 127.0.0.1)
  --port <u16>              HTTP port for MCP + WebGUI (default: 8080)
  --region <i64>            Tailpeer DERP region ID (-1 = lowest latency, default: -1)
  --derp-map <url>          Custom DERP map JSON URL (optional)
  --no-tunnel               Disable tailpeer (for local GUI/MCP smoke testing)
  --print-mcp-token         Also print initial MCP token to stdout (default: GUI-only)
  --verbose                 Enable debug logging on stderr

mhpc executor [options]
  --server <tc-addr>        Tailpeer tc... address from `mhpc serve` (or env MHPC_SERVER_ADDR)
  --name <string>           Human-readable cluster/executor name (default: hostname)
  --workdir <path>          Initial default sandbox working directory (optional)
  --bwrap-path <path>       Path to bubblewrap binary (default: "bwrap")
  --strict-sandbox          Enforce sandbox even for WebGUI file browser requests
  --derp-map <url>          Custom DERP map JSON URL (optional)
  --verbose                 Enable debug logging on stderr

mhpc --version | --help
```

### 11.2 Error & Result Conventions

```cpp
namespace mhpc {

enum class ErrorOpcode : std::uint32_t {
  InvalidArgument = 1,
  Unauthorized = 2,
  PermissionDenied = 3,
  NotFound = 4,
  ProtocolError = 5,
  Disconnected = 6,
  Timeout = 7,
  IoFailure = 8,
  SlurmUnavailable = 9,
  SlurmCommandFailed = 10,
  SandboxViolation = 11,
  SubprocessFailed = 12,
  InternalError = 13,
};

struct MhpcError {
  ErrorOpcode opcode = ErrorOpcode::InternalError;
  std::int32_t sys_errno = 0;
  std::string message;
};

template <typename T> using Result = tl::expected<T, MhpcError>;

} // namespace mhpc
```

Logging uses `<fmt/format.h>` exclusively to `stderr` (`[mhpc][INFO] ...`, `[mhpc][WARN] ...`, `[mhpc][ERROR] ...`, `[mhpc][DEBUG] ...`). Tokens and secrets are **never** logged to stderr.

---

## 12. Testing Strategy

All unit tests use `doctest` (`mhpc_unit_tests`) and run offline without Slurm or external DERP relays:

1. **`test_crypto_token.cpp`:** Uniqueness across generated tokens, exact hex length, constant-time match/mismatch (including different lengths).
2. **`test_sandbox.cpp`:**
   - `PathJail`: relative path resolution, `..` traversal rejection, NUL byte rejection, real symlink pointing outside allowed prefix rejected, longest-prefix override (`rw` parent + `deny` child, `ro` parent + `rw` child), non-existent write target under `rw` allowed vs under `ro` rejected, `/` read-write rejected.
   - `BwrapBuilder`: exact argv assertions for default policy, `allow_network` on/off (`--share-net` vs `--unshare-net`), individual namespace toggles, mount sorting (shallow before deep), `Deny` → `--tmpfs`, `--clearenv`, `--chdir`, `--` command separation.
3. **`test_slurm_parser.cpp`:**
   - Realistic multi-partition `sinfo`, multi-node `sinfo --Node`, multi-line/oneliner `scontrol show node` (with GPUs/TRES/NIC features), `squeue`, `scontrol show job`, `sacct --parsable2`, and `sbatch --parsable` (`12345` and `12345;cluster`) fixtures.
   - `sbatch` argv builder: verifies `-n`, `-N`, `--exclusive`, `-p`, `-q`, `-A`, `-D`, `-o`, `-e`, and rejects shell metacharacters, leading-dash injection (`-p "--export=ALL"`), invalid job IDs, and out-of-sandbox stdio paths.
4. **`test_rpc.cpp`:** Frame encoding/decoding across split 1-byte chunks and coalesced multi-frame chunks, oversized frame rejection (>16 MiB), `RpcMux` concurrent out-of-order responses, per-request timeout via `dojio::Timer`, clean failure of pending calls on disconnect.
5. **`test_sandbox_fs.cpp`:** Runs real `dojio::RingEngine` async `SandboxFs` operations (`list`, `write`, `read` with offset/max_bytes, `mkdir`, log tailing) inside a temp directory, verifying symlink escape rejection and read-only mount enforcement.
6. **`test_mcp.cpp`:** Wires `McpHandler` + `ExecutorRegistry` ↔ `MockRpcLink` ↔ `ExecutorApp` (with `MockSubprocessRunner` returning Slurm fixtures + real temp-dir `SandboxFs`). Exercises full MCP session flow (`initialize`, `Mcp-Session-Id`, `tools/list`, and calling all 13 tools + error cases).
7. **`test_web_gui.cpp`:** Exercises `HttpFrontend` routing: unauthenticated redirect/401, `/login` cookie issuance, `/`, `/ui/executors`, `/ui/executors/{id}/resources`, `/ui/executors/{id}/nodes/{name}`, `/ui/executors/{id}/files` + multipart upload + download, `/ui/executors/{id}/sandbox` GET & POST policy roundtrip, HTML XSS escaping.
8. **`test_http_integration.cpp`:** Starts a real `kiwaii::http::HttpServer` on `127.0.0.1:0` and issues live HTTP requests via `kiwaii::http::HttpClient` to verify `POST /mcp` (`initialize` + `tools/list` + `tools/call` over `MockRpcLink`) and `GET /login` / `POST /login` / `GET /` over TCP loopback.
9. **Benchmark (`nanobench_rpc_codec.cpp`):** Measures RPC frame encode/decode throughput and `sinfo`/`squeue` parser throughput.

---

## 13. Concrete Implementation Order & Acceptance Criteria

Execute in bottom-up order so every step compiles and passes tests before moving on:

1. **Step 1 — Scaffold, CMake & Nix:** Copy `.clang-format` and `misc/*.md` from `dojio`; write `mhpc.pc.in`, `CMakeLists.txt`, `external/CMakeLists.txt`, `src/CMakeLists.txt`, `package.nix`, `dependencies.nix`, `default.nix`, `flake.nix`, `Taskfile.yml`, `AGENTS.md`, `version.{hpp,cpp}`, `error.{hpp,cpp}`, `log.{hpp,cpp}`, `json_util.hpp`, `crypto_token.{hpp,cpp}` + `test_crypto_token.cpp`. Verify `nix develop -c cmake -G Ninja -B build-agent . && nix develop -c ninja -C build-agent && ctest --test-dir build-agent -V`.
2. **Step 2 — Sandbox & Slurm Pure Core:** Implement `sandbox.{hpp,cpp}` (`SandboxPolicy`, `PathJail`, `BwrapBuilder`), `slurm_types.hpp`, `slurm_parser.{hpp,cpp}`, `test_sandbox.cpp`, `test_slurm_parser.cpp`.
3. **Step 3 — Async Subprocess & Sandboxed FS:** Implement `subprocess.{hpp,cpp}` (`SubprocessRunner`), `sandbox_fs.{hpp,cpp}` (`SandboxFs`), `mock_subprocess.hpp`, `test_sandbox_fs.cpp`.
4. **Step 4 — RPC Protocol & Tailpeer Transport:** Implement `rpc_protocol.{hpp,cpp}`, `rpc_session.{hpp,cpp}`, `mock_rpc_link.hpp`, `test_rpc.cpp`, `nanobench_rpc_codec.cpp`.
5. **Step 5 — Executor & Server Core:** Implement `executor_registry.{hpp,cpp}`, `executor_app.{hpp,cpp}`, `mcp_protocol.{hpp,cpp}`, `test_mcp.cpp`.
6. **Step 6 — WebGUI, HTTP Frontend & CLI:** Implement `web_assets.hpp`, `web_gui.{hpp,cpp}`, `http_frontend.{hpp,cpp}`, `server_app.{hpp,cpp}`, `main.cpp`, `test_web_gui.cpp`, `test_http_integration.cpp`.
7. **Step 7 — Polish, Formatting & Nix Verification:** Run `clang-format --dry-run --Werror`, full `ctest -V`, and verify `nix build .#mhpc` and `nix build .#tests` succeed.

### Milestone 1 Acceptance Test

All of the following MUST pass:
1. `cmake -G Ninja -B build-agent . && ninja -C build-agent` builds `libmhpc.a`, `mhpc`, `mhpc_unit_tests`, and `nanobench_rpc_codec` with zero warnings (`-Wall -Wextra -Wpedantic -Werror=conversion`).
2. `ctest --test-dir build-agent --output-on-failure` passes 100% of `doctest` suites including the live loopback `kiwaii::http::HttpServer` MCP & WebGUI integration test.
3. `./build-agent/src/mhpc --help`, `mhpc serve --help`, `mhpc executor --help`, and `mhpc --version` work cleanly.
4. Smoke run: starting `mhpc serve --port <P> --no-tunnel` prints the WebGUI token to `stdout`, rejects unauthenticated `/mcp` with `401`, authenticates `/login` with the printed token, renders `/` and `/ui/executors` with HTMX, and serves `initialize` + `tools/list` on `/mcp` using the displayed MCP token.
5. `clang-format --dry-run --Werror` reports zero formatting violations across `include/` and `src/`.
6. `nix build .#mhpc` and `nix build .#tests` succeed hermetically.