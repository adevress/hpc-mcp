# `mcp-hpc` (`mhpc`) — Detailed Implementation Plan

> Canonical engineering plan for the attended twin-process HPC controller
> described in [`design-doc.md`](./design-doc.md).
>
> Sources: the `oracle` design pass (kept verbatim in
> [`implementation-proposal.md`](./implementation-proposal.md)), the Dojio
> guidelines (`../misc/CODE_GUIDELINES.md`, `../misc/DOJIO_USAGE_GUIDELINE.md`,
> `../misc/PACKAGING_GUIDELINES.md`), and the first implementation + review
> cycle. Status markers (`[done]`, `[partial]`, `[deferred]`) reflect what is in
> the tree today; see §15.

---

## 1. One-line summary

Ship **one C++20 binary, two subcommands**:

- `mhpc serve` (user workstation) — one `dojio::RingEngine` hosting a
  `tailpeer::Server` tunnel and a `kiwaii::http::HttpServer` that exposes the
  **Streamable-HTTP MCP endpoint** and an **HTMX WebGUI** on a single port.
- `mhpc executor` (cluster login node) — one `dojio::RingEngine` hosting a
  `tailpeer::Client`, executing Slurm CLI queries/submissions and sandboxed
  filesystem operations, and enforcing the operator's sandbox with bubblewrap.

The `tc...` capability address printed by `serve` is the only secret needed to
attach an executor; the WebGUI/MCP tokens gate the agent-facing surfaces.

---

## 2. Goals, non-goals, and milestone 1

### Goals

- Give an AI agent structured, **least-privilege** access to a Slurm cluster
  through MCP instead of raw SSH + shell.
- Never expose the distributed filesystem, the scheduler, or the login node
  beyond an operator-defined **sandbox policy**.
- Avoid excessive frontend usage by making discovery cheap (typed tools) and by
  supporting debug-partition execution later.
- Keep the design **single-threaded, value-based, share-nothing** per the Dojio
  rules: one `RingEngine`, no locks on the hot path, no blocking.

### Non-goals (milestone 1)

- Multi-cluster registry, quotas, SSE resource subscriptions, job cancellation,
  bulk data/software transfer, database persistence.

### Milestone-1 deliverable

A compiling, formatted, unit-tested, runnable vertical slice:

1. CMake + Nix packaging per PACKAGING_GUIDELINES.
2. `mhpc serve` / `mhpc executor` CLI (cxxopts), `--help`, `--version`.
3. Versioned length-prefixed JSON RPC over the tunnel, with a transport seam
   (`RpcLink`) so the whole slice is testable without DERP relays.
4. Three tokens: WebGUI (stdout + cookie), MCP (GUI + Bearer), tunnel (`tc...`).
5. Streamable-HTTP MCP server with sessions and **13 tools**.
6. Non-blocking Slurm CLI integration (detection, argv builders, parsers,
   `sbatch`).
7. Sandbox: `SandboxPolicy`, `PathJail`, `BwrapBuilder`, async `SandboxFs`.
8. HTMX WebGUI (login, dashboard, executor table, token rotation, resource /
   file / sandbox / job views).
9. doctest unit tests + a nanobench microbenchmark.

---

## 3. Architecture

```
                          user workstation                         HPC login node
   ┌──────────────────────── mhpc serve ────────────────────────┐   ┌──────── mhpc executor ────────┐
   │  dojio::RingEngine (single thread)                         │   │  dojio::RingEngine            │
   │   ├─ tailpeer::Server  ── tc... ── encrypted tunnel ───────┼───┤  └─ tailpeer::Client           │
   │   │      └─ RpcSession (RpcMuxCore)                        │   │        └─ RpcSession           │
   │   └─ kiwaii::HttpServer                                    │   │  SlurmClient (posix_spawn)     │
   │        ├─ /mcp        (Bearer, Mcp-Session-Id)             │   │  SandboxFs  (dojio io_uring)   │
   │        └─ / ,/ui/* ,/assets/* (cookie/Bearer)              │   │  PathJail + bwrap              │
   └────────────────────────────────────────────────────────────┘   └────────────────────────────────┘
             ▲                          │
        WebGUI│            MCP JSON-RPC │        the agent
```

### 3.1 Tunnel topology

- **Tunnel port:** `k_rpc_tunnel_port = 4201`.
- **Server:** `tailpeer::Server::create` with `served_tcp_ports = {4201,4201}`,
  then `set_on_tcp(...)` + `start(...)`. `start` prints the `tc...` capability
  address, which is also shown/pushed to the WebGUI.
- **Executor:** parses `--server <tc...>` with `tailpeer::parse_addr`, creates a
  `tailpeer::Client`, then `dial_tcp_port(4201, ...)`.
- **Identity:** each connected executor's `stream.peer_key()` (a `NodePublic`)
  is its unforgeable id. Security is inherited from tailpeer: PSK AEAD over
  ChaCha20-Poly1305, X25519 node identity, direct-UDP-first with DERP fallback.

---

## 4. Repository layout

```
mcp-hpc/
├── CMakeLists.txt              # version from mhpc.pc.in, flags, install
├── mhpc.pc.in                  # pkg-config metadata + single version source
├── external/CMakeLists.txt     # external (pkg-config) + embedded (FetchContent)
├── flake.nix dependencies.nix default.nix package.nix   # Nix entry points
├── Taskfile.yml .clang-format AGENTS.md
├── misc/{CODE_GUIDELINES,DOJIO_USAGE_GUIDELINE,PACKAGING_GUIDELINES}.md
├── instructions/{design-doc,implementation-proposal,plan-mcp-hpc}.md
├── include/mhpc/               # public headers
│   ├── error.hpp log.hpp version.hpp json.hpp crypto_token.hpp
│   ├── sandbox.hpp sandbox_fs.hpp subprocess.hpp
│   ├── slurm_types.hpp slurm_parser.hpp slurm_client.hpp
│   ├── rpc_protocol.hpp rpc_session.hpp
│   ├── mcp_protocol.hpp executor_registry.hpp
│   ├── web_gui.hpp http_frontend.hpp
│   ├── server_app.hpp executor_app.hpp
└── src/
    ├── mhpc/                   # implementation (+ json_util.hpp, web_assets.hpp)
    ├── tests/                  # doctest suites + entry point
    └── benches/                # nanobench_rpc_codec.cpp
```

Namespace: `mhpc`. Static library `libmhpc.a`, executable `mhpc`.

---

## 5. Build & dependency resolution

Classification follows PACKAGING_GUIDELINES Step#1–#4:

| Dependency | Kind | Resolution |
|---|---|---|
| `dojio` | external (public API) | pkg-config → `find_package` → header/lib |
| `kiwaii` | external (framework) | pkg-config → `find_package` → header/lib |
| `tailpeer` | external (framework) | pkg-config → `find_package` → header/lib |
| `simdjson` | external (all JSON parsing) | pkg-config → `find_package` → header/lib |
| `fmt` | external | pkg-config → `find_package` |
| `tl-expected` | external (header-only) | shipped by dojio; dedicated package preferred |
| `libsodium`, `OpenSSL`, `zlib`, `Threads` | external (transitive static libs) | pkg-config / `find_package` |
| `cxxopts`, `doctest`, `nanobench` | embedded (test/CLI only) | `FetchContent`, sources injected by Nix |

- `mhpc_lib` links `PUBLIC mhpc_ext::tl_expected dojio` and `PRIVATE
  mhpc_runtime mhpc_crypto` — the composite interfaces that add the static-archive
  transitive libs the `.pc` files omit.
- Options: `MHPC_LTO`, `MHPC_SANITIZER_ADDRESS`, `MHPC_SANITIZER_UNDEFINED`,
  `MHPC_BUILD_TESTS`, `MHPC_BUILD_BENCHES`.
- Nix: `dependencies.nix` pins nixpkgs and injects dojio/kiwaii/tailpeer;
  `package.nix` takes every dep as a lambda parameter (no URLs/versions) and
  passes `FETCHCONTENT_SOURCE_DIR_{CXXOPTS,DOCTEST,NANOBENCH}` +
  `FETCHCONTENT_FULLY_DISCONNECTED`; `default.nix` returns the nixpkgs union
  plus local targets and a `devShell`; `flake.nix` maps flake inputs to targets
  (`mhpc`, `tests`, `format`, `formatCheck`, sanitizer variants).

---

## 6. Server ↔ executor RPC protocol

### 6.1 Framing

`[u32 big-endian length][UTF-8 JSON payload]`, `k_rpc_protocol_version = 1`,
`k_max_rpc_frame_bytes = 16 MiB`. `RpcFrameDecoder` reassembles split/coalesced
frames and rejects zero/oversized lengths with `ProtocolError`.
Writes are serialized through a FIFO queue with one in-flight `write`.

### 6.2 Envelopes

```jsonc
{ "v":1, "kind":"req",  "id":42, "method":"slurm.list_partitions", "params":{...} }
{ "v":1, "kind":"res",  "id":42, "ok":true,  "result":{...} }
{ "v":1, "kind":"res",  "id":42, "ok":false, "error":{"code":"permission_denied","message":"...","errno":13} }
{ "v":1, "kind":"note", "id":0,  "method":"executor.hello", "params":{...} }
```

- `id` is monotonic per sender; `0` marks notifications.
- Pending calls live in `RpcMuxCore` with a deadline + handler; a 1 s timer
  expires them; on disconnect `fail_all(Disconnected)` fires.
- `RpcSession` is the async wrapper over an `RpcLink`; `TailpeerRpcLink` adapts a
  `tailpeer::TcpStream`, and a mock link enables hermetic tests.

### 6.3 Methods

| Direction | Method | Purpose |
|---|---|---|
| Exec→Srv | `executor.hello` | capabilities, versions, default policy |
| ↔ | `executor.ping` | liveness |
| Srv→Exec | `sandbox.get_policy` / `sandbox.set_policy` | read / update (+ merge) |
| Srv→Exec | `slurm.overview`, `slurm.list_partitions`, `slurm.list_nodes`, `slurm.get_node_hardware` | cluster discovery |
| Srv→Exec | `slurm.submit_job`, `slurm.list_jobs`, `slurm.get_job`, `slurm.get_job_logs` | jobs |
| Srv→Exec | `fs.list`, `fs.read`, `fs.write`, `fs.mkdir` | sandboxed filesystem |

---

## 7. MCP layer (Streamable-HTTP)

### 7.1 Transport & sessions

- Endpoint `/mcp` on the same port as the GUI.
- `Authorization: Bearer <mcp_token>` on every request (constant-time).
- `POST /mcp` — JSON-RPC 2.0 (`initialize`, `notifications/initialized`,
  `ping`, `tools/list`, `tools/call`). `initialize` returns
  `protocolVersion: 2025-03-26`, `capabilities.tools`, `serverInfo`, and a
  fresh `Mcp-Session-Id` (CSPRNG, LRU-bounded to 128).
- `DELETE /mcp` — drop the session. `GET /mcp` — `405` in milestone 1 (SSE
  deferred).
- Protocol errors are JSON-RPC `error` with standard codes; **tool execution
  failures** are `200` with `result.isError = true`.

### 7.2 Tools

Output envelope: `{content:[{type:"text",text:<json>}], structuredContent, isError}`.

| # | Tool | Executor binding |
|---|---|---|
| 1 | `cluster_list_executors` | local |
| 2 | `slurm_get_cluster_overview` | `slurm.overview` |
| 3 | `slurm_list_partitions` | `slurm.list_partitions` |
| 4 | `slurm_list_nodes` | `slurm.list_nodes` |
| 5 | `slurm_get_node_hardware` | `slurm.get_node_hardware` |
| 6 | `slurm_submit_job` | `slurm.submit_job` |
| 7 | `slurm_list_jobs` | `slurm.list_jobs` |
| 8 | `slurm_get_job` | `slurm.get_job` |
| 9 | `slurm_get_job_logs` | `slurm.get_job_logs` |
| 10 | `sandbox_get_policy` | `sandbox.get_policy` |
| 11 | `sandbox_fs_list` | `fs.list` |
| 12 | `sandbox_fs_read` | `fs.read` |
| 13 | `sandbox_fs_write` | `fs.write` |

Executor selection: explicit `executor_id`, else the sole connected executor,
else a structured error telling the agent to call `cluster_list_executors`.
`bypass_sandbox` is **never** set on MCP calls (GUI-only concept, deferred).

---

## 8. Slurm integration (executor)

### 8.1 Non-blocking subprocess

`ISubprocessRunner` → `AsyncSubprocessRunner`: `pipe2(O_CLOEXEC)` +
`posix_spawnp` with file actions + `dojio::read`/`dojio::write` on the pipe FDs +
`dojio::Timer` timeout (`SIGKILL`) + `waitpid(WNOHANG)` reaping. `MockSubprocessRunner`
returns canned results for tests. No `/bin/sh` is ever used to run commands.

### 8.2 Detection & argv safety

- `detect`: `sinfo --version` + `bwrap --version`; graceful
  `slurm_available = false` on non-Slurm hosts.
- Validation: identifiers `[A-Za-z0-9_.:@/-]`, no leading `-`, ≤ 128 chars;
  `job_id` `^[0-9]+(_[0-9]+)?$`; `mem` `<int><suffix>`; `time_limit` digits/`-`/`:`.
- Commands: `sinfo -h --Format=...`, `sinfo -h -N --Format=...`,
  `scontrol show node --oneliner`, `squeue -h --Format=...` (header tolerated),
  `scontrol show job --oneliner` → `sacct --parsable2` fallback,
  `sbatch --parsable` with the script on stdin.
- Parsers are pure (`slurm_parser`) and unit-tested; `A/I/O/T` fields are read
  as `[alloc, idle, other, total]`.

---

## 9. Sandbox model

### 9.1 Policy

```cpp
enum class MountMode : uint8_t { Deny, ReadOnly, ReadWrite };
struct MountRule { std::string path; MountMode mode; };
struct SandboxPolicy {
  std::string working_dir;
  std::vector<MountRule> mounts;
  std::vector<std::string> env_allowlist;
  std::bitset<10> flags;   // unshare{user,pid,ipc,uts,cgroup}, allow_network,
                           // die_with_parent, new_session, clearenv, mount_system_ro
  static SandboxPolicy make_default(std::string workdir);
};
```

Safe default: all namespaces unshared, network denied, workdir read-write.
A bare `working_dir` update replaces mounts with a single read-write mount of
that directory (so the GUI form can never leave the jail mount-less).

### 9.2 `PathJail` (confinement)

1. Reject empty / NUL / control characters.
2. Resolve relative paths against `working_dir`.
3. Canonicalize with `realpath` (existing ancestor + plain-name remainder for
   creates).
4. Longest-prefix match against canonical mounts (`p == r` or `p` under `r/`).
   `Deny`/no match → `PermissionDenied`; writes require `ReadWrite`.
5. `SandboxFs` opens with `O_NOFOLLOW | O_CLOEXEC` to block final-component
   symlink swaps.

### 9.3 `bwrap` argv

`build_bwrap_argv(policy, bwrap_bin, command)` emits, in order:
`--die-with-parent`, `--new-session`, `--unshare-{user,pid,ipc,uts}`,
`--unshare-cgroup-try`, `--share-net`/`--unshare-net`, optional `--clearenv`
(+ `PATH`, `HOME`, allowlisted vars), system read-only mounts
(`/usr`, `/bin`, `/sbin`, `/lib`, `/lib64`, `/etc/alternatives`, `/nix`,
`/proc`, `/dev`, `/tmp`), policy mounts sorted shallow→deep
(`--ro-bind` / `--bind` / `--tmpfs`), `--chdir`, `--`, command.

`slurm_submit_job` with `sandbox_wrap: true` prefixes the user script with
`exec <shell-quoted bwrap argv>` before piping it to `sbatch`; `-D/-o/-e` are
validated with `PathJail::validate_write`.

---

## 10. WebGUI (HTMX)

- Embedded HTMX 2.0.4 + stylesheet served from `/assets/*` (offline-capable).
- Auth: `POST /login` sets an `HttpOnly; SameSite=Strict` cookie; `/` and
  `/ui/*` redirect to `/login` when absent; Bearer also accepted.
- Routes: dashboard (`/`), executor table (`/ui/executors`), token rotation
  (`POST /ui/mcp-token/rotate`), disconnect (`POST /ui/executors/{id}/disconnect`),
  and per-executor tabs for resources, files, sandbox and jobs.
- All interpolated data passes through `html_escape` (XSS-safe).
- Milestone-1 detail tabs render the executor JSON payload; the dedicated
  table/fragment renderers exist but are not yet wired.

---

## 11. CLI, errors, logging

```
mhpc serve   [--bind 127.0.0.1] [--port 8080] [--region -1] [--derp-map URL]
             [--no-tunnel] [--print-mcp-token] [--verbose]
mhpc executor [--server tc...] [--name NAME] [--workdir DIR] [--bwrap-path bwrap]
             [--strict-sandbox] [--derp-map URL] [--verbose]
mhpc --version | --help
```

- `ErrorOpcode` (13 values) + `MhpcError {opcode, sys_errno, message}`;
  `Result<T>` is `tl::expected<T, MhpcError>` with implicit error conversion.
- Logging via libfmt to stderr; tokens are never logged.

---

## 12. Testing strategy

| Suite | Covers |
|---|---|
| `test_json` | simdjson parse, dump round-trip, escaping, malformed input |
| `test_crypto_token` | entropy/format/constant-time compare |
| `test_sandbox` | `PathJail` traversal/symlink/mount modes, exact `bwrap` argv |
| `test_slurm_parser` | sinfo/scontrol/squeue/sacct/sbatch fixtures + injection rejection |
| `test_rpc` | framing split/coalesce, oversize reject, mux correlation/timeout/fail-all |
| `test_mcp` | 13 tools, JSON-RPC parsing, sessions, tool planning, envelopes |
| `test_web_gui` | escaping, login page, dashboard, table XSS, log fragment |

Plus `nanobench_rpc_codec` (frame encode/decode, sinfo parse). The async
`SandboxFs`/HTTP integration tests and the `MockRpcLink`/`MockSubprocessRunner`
headers from the proposal are not yet added.

---

## 13. Implementation order (as executed)

1. Scaffold + CMake + Nix + version/error/log/json/crypto + token test.
2. Pure core: sandbox (`PathJail`, `BwrapBuilder`) and Slurm parser.
3. Async subprocess + `SandboxFs`.
4. RPC protocol + tailpeer transport.
5. Executor & server core: registry, executor app, MCP protocol.
6. WebGUI, HTTP frontend, CLI.
7. Polish: clang-format, `ctest -V`, `nix build .#mhpc`/`.#tests`.

---

## 14. Acceptance criteria

- Clean CMake/Ninja build; `ctest` 100% green.
- `mhpc`/`serve`/`executor` help and `--version` work.
- `serve --no-tunnel` prints tokens; unauthenticated `/mcp` → 401; login works;
  `initialize` → `Mcp-Session-Id` → `tools/list` → `tools/call` works.
- `clang-format --dry-run --Werror` clean; `nix build .#mhpc`/`.#tests`/
  `.#formatCheck` succeed.

---

## 15. Status against this plan

### Implemented `[done]`
- CLI + packaging; version/error/log/JSON (simdjson)/crypto token.
- Sandbox policy, `PathJail` (enforced for all MCP `fs.*`), `bwrap` argv builder.
- Slurm parsers + argv builders + injection validation; async subprocess.
- RPC framing, mux, `RpcLink`/`TailpeerRpcLink`, executor registry.
- MCP sessions + 13 tool schemas; `tools/list`, `tools/call`, local
  `cluster_list_executors`, remote dispatch to all executor methods including
  `fs.mkdir` and `slurm.get_job_logs`.
- HTMX login/dashboard/executor table/token rotation; auth on both surfaces.
- Disconnect handling: closed sessions fail calls immediately and the server
  drops the executor.

### Partial `[partial]`
- `SandboxFs::list` and a few fast syscalls run inline on the RingEngine.
- GUI resource/file/sandbox/job tabs return raw JSON; upload/download/log routes
  and the dedicated renderers are unwired; `--strict-sandbox` is unused.
- A few async callbacks capture `this`/process-lifetime pointers instead of
  passing values (`server_app`, `executor_app`, `slurm_client` detect).
- `slurm.overview` returns partitions only; `slurm_get_job_logs` resolves
  `StdOut`/`StdErr` via `get_job` (no synthetic paths yet).

### Deferred `[deferred]`
- `GET /mcp` SSE stream and resource subscriptions.
- `slurm_cancel_job`, job history, per-executor quotas, persisted config.
- Debug-partition helper, chunked bulk data/software transfer.
- Structured audit log, TLS/Unix-socket listener, on-node hardware probes.

---

## 16. Risks & watch-items

- GCC LTO archives require the matching Nix toolchain (system GCC cannot link
  the store's LTO objects); build in `nix develop` or via `nix build`.
- `tailpeer`'s PACKAGING split is not on `github:adevress/tailpeer` master yet,
  so the flake pins a local path and plain `nix-build ./default.nix` needs
  `tailpeer` passed explicitly.
- TOCTOU between `realpath` validation and `open_at` is mitigated by
  `O_NOFOLLOW`; `openat2(RESOLVE_BENEATH)` is the stronger follow-up.
- Subprocess timeouts `SIGKILL` only the direct child; process-group handling is
  a follow-up.
