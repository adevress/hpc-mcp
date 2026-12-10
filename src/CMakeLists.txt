# ---------------------------------------------------------------------------
# libmhpc: static library, the `mhpc` CLI, unit tests and benchmarks.
# ---------------------------------------------------------------------------

set(MHPC_LIB_SOURCES
  mhpc/json.cpp
  mhpc/error.cpp
  mhpc/log.cpp
  mhpc/version.cpp
  mhpc/crypto_token.cpp
  mhpc/sandbox.cpp
  mhpc/slurm_parser.cpp
  mhpc/rpc_protocol.cpp
  mhpc/rpc_session.cpp
  mhpc/subprocess.cpp
  mhpc/slurm_client.cpp
  mhpc/sandbox_fs.cpp
  mhpc/mcp_protocol.cpp
  mhpc/access_control.cpp
  mhpc/host_info.cpp
  mhpc/executor_monitor.cpp
  mhpc/access_control.cpp
  mhpc/host_info.cpp
  mhpc/executor_monitor.cpp
  mhpc/web_gui.cpp
  mhpc/executor_registry.cpp
  mhpc/executor_app.cpp
  mhpc/http_frontend.cpp
  mhpc/server_app.cpp
)

set(MHPC_INTERNAL_HEADERS
  mhpc/json_util.hpp
  mhpc/web_assets.hpp
)

# Served from /assets/*: embedded into web_assets.hpp with `#embed`.
set(MHPC_INTERNAL_ASSETS
  mhpc/assets/htmx.min.js
  mhpc/assets/style.css
)
set_source_files_properties(${MHPC_INTERNAL_ASSETS} PROPERTIES HEADER_FILE_ONLY TRUE)

add_library(mhpc_lib STATIC)
target_sources(mhpc_lib PRIVATE ${MHPC_LIB_SOURCES} ${MHPC_INTERNAL_HEADERS} ${MHPC_INTERNAL_ASSETS})
target_include_directories(
  mhpc_lib
  PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${MHPC_GENERATED_DIR}
)
target_link_libraries(
  mhpc_lib
  PUBLIC
    $<BUILD_INTERFACE:mhpc_ext::tl_expected>
    mhpc_ext::dojio
  PRIVATE
    mhpc_runtime
    mhpc_crypto
)
target_compile_options(mhpc_lib PRIVATE ${MHPC_COMMON_FLAGS})
target_link_options(mhpc_lib PRIVATE ${MHPC_COMMON_LINK_FLAGS})

add_executable(mhpc)
target_sources(mhpc PRIVATE mhpc/main.cpp)
target_link_libraries(mhpc PRIVATE mhpc_lib cxxopts::cxxopts mhpc_runtime mhpc_crypto)
target_compile_options(mhpc PRIVATE ${MHPC_COMMON_FLAGS})
target_link_options(mhpc PRIVATE ${MHPC_COMMON_LINK_FLAGS})

if(MHPC_BUILD_TESTS)
  add_executable(mhpc_unit_tests)
  target_sources(
    mhpc_unit_tests
    PRIVATE
      tests/entry_point_unit_test.cpp
      tests/test_json.cpp
      tests/test_crypto_token.cpp
      tests/test_sandbox.cpp
      tests/test_slurm_parser.cpp
      tests/test_rpc.cpp
      tests/test_mcp.cpp
      tests/test_web_gui.cpp
      tests/test_access_control.cpp
      tests/test_host_info.cpp
      tests/test_access_control.cpp
      tests/test_host_info.cpp
  )
  target_include_directories(mhpc_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(mhpc_unit_tests PRIVATE mhpc_lib doctest::doctest mhpc_runtime mhpc_crypto)
  target_compile_options(mhpc_unit_tests PRIVATE ${MHPC_COMMON_FLAGS})
  target_link_options(mhpc_unit_tests PRIVATE ${MHPC_COMMON_LINK_FLAGS})
  add_test(NAME mhpc_unit_tests_exe COMMAND mhpc_unit_tests)
endif()

if(MHPC_BUILD_BENCHES)
  add_executable(nanobench_rpc_codec)
  target_sources(nanobench_rpc_codec PRIVATE benches/nanobench_rpc_codec.cpp)
  target_link_libraries(nanobench_rpc_codec PRIVATE mhpc_lib nanobench::nanobench mhpc_runtime)
  target_compile_options(nanobench_rpc_codec PRIVATE ${MHPC_COMMON_FLAGS})
  target_link_options(nanobench_rpc_codec PRIVATE ${MHPC_COMMON_LINK_FLAGS})
endif()
