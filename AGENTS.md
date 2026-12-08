# mcp-hpc engineering notes

- Follow the Dojio C++20/MISRA style in `misc/CODE_GUIDELINES.md` and
  `misc/DOJIO_USAGE_GUIDELINE.md`.
- Dependency resolution follows `misc/PACKAGING_GUIDELINES.md`.
- Public headers live under `include/mhpc/`; implementation details stay in
  `src/mhpc/`.
- Use `tl::expected` / `mhpc::Result<T>` for fallible operations.
- JSON is parsed with `simdjson` behind `mhpc::json_parse`; no other JSON library.
- Never block the `dojio::RingEngine` thread; use `dojio` operations and timers
  and continuation-passing style.
- Never capture references or `this` in a `dojio` callback; pass values.
- Tests: `ctest --output-on-failure`. Formatting: `task format`.
