# ---------------------------------------------------------------------------
# Dependency resolution for mhpc (see misc/PACKAGING_GUIDELINES.md).
#
# dojio, kiwaii, tailpeer, simdjson, fmt and tl-expected are *external*
# dependencies (Step#1/Step#3 of the guidelines): each is built by its own Nix
# recipe and this project only links against the installed library. They are
# located here through pkg-config first, then a CMake package config, then a
# plain header/library lookup: mhpc never builds nor fetches them.
#
# cxxopts (CLI), doctest (tests) and nanobench (benchmarks) are *embedded*
# dependencies (Step#2/Step#4): they stay fetched with FetchContent. The Nix
# build hands their nixpkgs source trees through FETCHCONTENT_SOURCE_DIR_<NAME>
# so the sandboxed configure step stays offline.
# ---------------------------------------------------------------------------

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)

# Resolve an external dependency into the imported-style target
# mhpc_ext::<name>. Resolution order: pkg-config, then a CMake package config,
# then a plain header/library lookup.
function(mhpc_find_external name)
  cmake_parse_arguments(
    _dep
    "HEADER_ONLY"
    "PKG_CONFIG;CMAKE_PACKAGE;HEADER"
    "CMAKE_TARGETS;LIBRARIES"
    ${ARGN}
  )

  add_library(mhpc_ext_${name} INTERFACE)
  add_library(mhpc_ext::${name} ALIAS mhpc_ext_${name})

  if(_dep_PKG_CONFIG)
    pkg_check_modules(MHPC_PC_${name} QUIET IMPORTED_TARGET GLOBAL ${_dep_PKG_CONFIG})
    if(MHPC_PC_${name}_FOUND)
      target_link_libraries(mhpc_ext_${name} INTERFACE PkgConfig::MHPC_PC_${name})
      return()
    endif()
  endif()

  if(_dep_CMAKE_PACKAGE)
    find_package(${_dep_CMAKE_PACKAGE} QUIET)
    set(_targets_found ON)
    foreach(_target IN LISTS _dep_CMAKE_TARGETS)
      if(NOT TARGET ${_target})
        set(_targets_found OFF)
      endif()
    endforeach()
    if(_dep_CMAKE_TARGETS AND _targets_found)
      target_link_libraries(mhpc_ext_${name} INTERFACE ${_dep_CMAKE_TARGETS})
      return()
    endif()
  endif()

  find_path(MHPC_${name}_INCLUDE_DIR ${_dep_HEADER})
  if(NOT MHPC_${name}_INCLUDE_DIR)
    message(FATAL_ERROR "mhpc: cannot locate the ${name} dependency (missing header ${_dep_HEADER})")
  endif()
  target_include_directories(mhpc_ext_${name} INTERFACE ${MHPC_${name}_INCLUDE_DIR})

  if(NOT _dep_HEADER_ONLY)
    foreach(_lib IN LISTS _dep_LIBRARIES)
      find_library(MHPC_${name}_${_lib}_LIBRARY ${_lib})
      if(NOT MHPC_${name}_${_lib}_LIBRARY)
        message(FATAL_ERROR "mhpc: cannot locate the ${name} dependency (missing library ${_lib})")
      endif()
      target_link_libraries(mhpc_ext_${name} INTERFACE ${MHPC_${name}_${_lib}_LIBRARY})
    endforeach()
  endif()
endfunction()

mhpc_find_external(
  dojio
  PKG_CONFIG dojio
  CMAKE_PACKAGE dojio
  CMAKE_TARGETS dojio::dojio
  HEADER dojio/dojio.hpp
  LIBRARIES dojio
)
mhpc_find_external(
  kiwaii
  PKG_CONFIG kiwaii
  CMAKE_PACKAGE kiwaii
  CMAKE_TARGETS kiwaii::kiwaii
  HEADER kiwaii/kiwaii.hpp
  LIBRARIES kiwaii
)
mhpc_find_external(
  tailpeer
  PKG_CONFIG tailpeer
  CMAKE_PACKAGE tailpeer
  CMAKE_TARGETS tailpeer::tailpeer
  HEADER tailpeer/tailpeer.hpp
  LIBRARIES tailpeer
)
mhpc_find_external(
  simdjson
  PKG_CONFIG simdjson
  CMAKE_PACKAGE simdjson
  CMAKE_TARGETS simdjson::simdjson
  HEADER simdjson.h
  LIBRARIES simdjson
)
mhpc_find_external(
  fmt
  PKG_CONFIG fmt
  CMAKE_PACKAGE fmt
  CMAKE_TARGETS fmt::fmt
  HEADER fmt/format.h
  LIBRARIES fmt
)
# tl::expected is header-only and ships inside dojio's exported include tree in
# this environment (dojio installs tl/expected.hpp). Reuse that include path,
# preferring a dedicated package when the caller provides one.
add_library(mhpc_ext_tl_expected INTERFACE)
add_library(mhpc_ext::tl_expected ALIAS mhpc_ext_tl_expected)
find_path(MHPC_tl_expected_INCLUDE_DIR tl/expected.hpp)
if(MHPC_tl_expected_INCLUDE_DIR)
  target_include_directories(mhpc_ext_tl_expected INTERFACE ${MHPC_tl_expected_INCLUDE_DIR})
endif()
target_link_libraries(mhpc_ext_tl_expected INTERFACE mhpc_ext::dojio)

# Crypto / TLS: libsodium supplies the CSPRNG and constant-time comparison,
# OpenSSL and zlib are transitive dependencies of kiwaii's static archive.
mhpc_find_external(
  sodium
  PKG_CONFIG libsodium
  HEADER sodium.h
  LIBRARIES sodium
)
mhpc_find_external(
  openssl
  PKG_CONFIG openssl
  CMAKE_PACKAGE OpenSSL
  CMAKE_TARGETS OpenSSL::SSL OpenSSL::Crypto
  HEADER openssl/ssl.h
  LIBRARIES ssl crypto
)
mhpc_find_external(
  zlib
  PKG_CONFIG zlib
  CMAKE_PACKAGE ZLIB
  CMAKE_TARGETS ZLIB::ZLIB
  HEADER zlib.h
  LIBRARIES z
)

add_library(mhpc_crypto INTERFACE)
target_link_libraries(mhpc_crypto INTERFACE mhpc_ext::sodium mhpc_ext::openssl)

# The static kiwaii/tailpeer archives do not carry their implementation-only
# dependencies (fmt, zlib, OpenSSL, libsodium) on the plain pkg-config `Libs`
# line, so link them explicitly here as well.
add_library(mhpc_runtime INTERFACE)
target_link_libraries(
  mhpc_runtime
  INTERFACE
    mhpc_ext::tailpeer
    mhpc_ext::kiwaii
    mhpc_ext::dojio
    mhpc_ext::simdjson
    mhpc_ext::fmt
    mhpc_ext::sodium
    mhpc_ext::openssl
    mhpc_ext::zlib
    Threads::Threads
)

# ---------------------------------------------------------------------------
# Embedded dependencies: cxxopts (CLI), doctest (tests), nanobench (benchmarks).
# ---------------------------------------------------------------------------
include(FetchContent)

foreach(_dep CXXOPTS DOCTEST NANOBENCH)
  if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_${_dep} AND DEFINED ENV{FETCHCONTENT_SOURCE_DIR_${_dep})
    set(FETCHCONTENT_SOURCE_DIR_${_dep}
        "$ENV{FETCHCONTENT_SOURCE_DIR_${_dep}}"
        CACHE PATH "${_dep} source tree")
  endif()
endforeach()

set(CXXOPTS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CXXOPTS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CXXOPTS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(DOCTEST_NO_INSTALL ON CACHE BOOL "" FORCE)

FetchContent_Declare(
  cxxopts
  GIT_REPOSITORY https://github.com/jarro2783/cxxopts.git
  GIT_TAG v3.3.1
  GIT_SHALLOW TRUE
)
FetchContent_Declare(
  doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG v2.4.12
  GIT_SHALLOW TRUE
)
FetchContent_Declare(
  nanobench
  GIT_REPOSITORY https://github.com/martinus/nanobench.git
  GIT_TAG v4.3.11
  GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(cxxopts doctest nanobench)
