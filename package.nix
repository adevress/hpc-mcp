# Build recipe for mcp-hpc (see misc/PACKAGING_GUIDELINES.md).
#
# Every dependency is a lambda parameter and no dependency version or repository
# address appears here: external dependencies (dojio, kiwaii, tailpeer,
# simdjson, fmt, tl-expected, libsodium, OpenSSL, zlib) are resolved by
# dependencies.nix (or by the flake, which then calls nixpkgs' callPackage on
# this file) and the embedded CMake FetchContent dependencies (cxxopts,
# doctest, nanobench) arrive as packages whose `.src` trees are handed to
# FetchContent offline.
{
  lib,
  stdenv,
  cmake,
  ninja,
  pkg-config,
  clang-tools,
  makeWrapper,
  # external dependencies, built by their own repository's Nix recipe
  dojio,
  kiwaii,
  tailpeer,
  fmt,
  tl-expected,
  openssl,
  zlib,
  libsodium,
  simdjson,
  # runtime helper: the executor sandbox wraps commands with bubblewrap
  bubblewrap,
  # embedded test/benchmark/CLI dependencies whose source trees are handed to
  # CMake FetchContent so the sandboxed build never hits the network
  cxxopts,
  doctest,
  nanobench,
  # CMake options (CMakeLists.txt) exposed as build knobs
  mhpc_lto ? true,
  mhpc_sanitizer_address ? false,
  mhpc_sanitizer_undefined ? false,
}:

let
  version =
    let
      line = lib.findFirst (l: lib.hasPrefix "Version:" l) "" (
        lib.splitString "\n" (builtins.readFile ./mhpc.pc.in)
      );
      parsed = builtins.match "Version:[ \t]*([0-9]+\\.[0-9]+\\.[0-9]+)" line;
    in
    if parsed == null then "0.0.0" else builtins.head parsed;

  mhpcSrc = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      (./. + "/CMakeLists.txt")
      (./. + "/mhpc.pc.in")
      (./. + "/.clang-format")
      (./. + "/external")
      (./. + "/include")
      (./. + "/src")
    ];
  };

  fetch_content_source =
    name: source: lib.cmakeFeature "FETCHCONTENT_SOURCE_DIR_${name}" (toString source);

  lto_tools = lib.optionals (mhpc_lto && stdenv.cc.isGNU) [
    (lib.cmakeFeature "CMAKE_AR" "${stdenv.cc.cc}/bin/gcc-ar")
    (lib.cmakeFeature "CMAKE_RANLIB" "${stdenv.cc.cc}/bin/gcc-ranlib")
  ];

  commonInputs = {
    nativeBuildInputs = [
      cmake
      ninja
      pkg-config
    ];

    buildInputs = [
      dojio
      kiwaii
      tailpeer
      fmt
      tl-expected
      openssl
      zlib
      libsodium
      simdjson
    ];
  };

  meta = {
    description = "Attended twin-process HPC cluster control over MCP and tailpeer";
    homepage = "https://github.com/adevress/mcp-hpc";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
  };

  cmakeFlagsFor =
    { tests, benches }:
    [
      "-DCMAKE_BUILD_TYPE=RelWithDebInfo"
      (lib.cmakeBool "MHPC_BUILD_TESTS" tests)
      (lib.cmakeBool "MHPC_BUILD_BENCHES" benches)
      (lib.cmakeBool "MHPC_LTO" mhpc_lto)
      (lib.cmakeBool "MHPC_SANITIZER_ADDRESS" mhpc_sanitizer_address)
      (lib.cmakeBool "MHPC_SANITIZER_UNDEFINED" mhpc_sanitizer_undefined)
      (lib.cmakeBool "CMAKE_INTERPROCEDURAL_OPTIMIZATION" mhpc_lto)
      "-DCMAKE_INSTALL_LIBDIR=lib"
      "-DCMAKE_INSTALL_INCLUDEDIR=include"
      (fetch_content_source "CXXOPTS" cxxopts.src)
      (fetch_content_source "DOCTEST" doctest.src)
      (fetch_content_source "NANOBENCH" nanobench.src)
      (lib.cmakeBool "FETCHCONTENT_FULLY_DISCONNECTED" true)
    ]
    ++ lto_tools;

  mhpc = stdenv.mkDerivation {
    pname = "mhpc";
    inherit version;

    src = mhpcSrc;

    inherit (commonInputs) nativeBuildInputs buildInputs;
    nativeBuildInputs = commonInputs.nativeBuildInputs ++ [ makeWrapper ];

    cmakeFlags = cmakeFlagsFor {
      tests = false;
      benches = false;
    };

    # The executor wraps sandboxed commands with bubblewrap: put it on PATH for
    # the wrapped binary while still honouring an explicit --bwrap-path.
    postInstall = ''
      runHook prePostInstall
      wrapProgram "$out/bin/mhpc" --prefix PATH : ${lib.makeBinPath [ bubblewrap ]}
      runHook postPostInstall
    '';

    dontStrip = mhpc_lto;

    meta = meta // {
      mainProgram = "mhpc";
    };
  };

  tests = stdenv.mkDerivation {
    pname = "mhpc-tests";
    inherit version;

    src = mhpcSrc;

    inherit (commonInputs) nativeBuildInputs buildInputs;

    cmakeFlags = cmakeFlagsFor {
      tests = true;
      benches = true;
    };

    doCheck = true;

    checkPhase = ''
      runHook preCheck
      ctest --output-on-failure -R '^mhpc'
      runHook postCheck
    '';

    installPhase = ''
      runHook preInstall
      mkdir -p "$out"
      ctest -N -R '^mhpc' > "$out/tests-run.txt"
      echo "mhpc ${version}: ctest suite passed" >> "$out/tests-run.txt"
      runHook postInstall
    '';

    dontStrip = mhpc_lto;

    meta = meta // {
      description = "mhpc end-to-end test run";
    };
  };

  format = stdenv.mkDerivation {
    pname = "mhpc-format";
    inherit version;

    dontUnpack = true;
    nativeBuildInputs = [ clang-tools ];

    installPhase = ''
      runHook preInstall
      mkdir -p "$out/share/mhpc"
      cp -r --no-preserve=mode ${mhpcSrc}/include ${mhpcSrc}/src "$out/share/mhpc/"
      cp --no-preserve=mode ${mhpcSrc}/.clang-format "$out/share/mhpc/"
      chmod -R u+w "$out/share/mhpc"
      cd "$out/share/mhpc"
      clang-format -i $(find include src -type f \( -name '*.hpp' -o -name '*.cpp' \))
      runHook postInstall
    '';

    meta = meta // {
      description = "mhpc sources rewritten with clang-format";
    };
  };

  formatCheck = stdenv.mkDerivation {
    pname = "mhpc-format-check";
    inherit version;

    dontUnpack = true;
    nativeBuildInputs = [ clang-tools ];

    buildPhase = ''
      runHook preBuild
      clang-format --dry-run --Werror \
        $(find ${mhpcSrc}/include ${mhpcSrc}/src -type f \( -name '*.hpp' -o -name '*.cpp' \))
      runHook postBuild
    '';

    installPhase = ''
      runHook preInstall
      mkdir -p "$out"
      touch "$out/format-ok"
      runHook postInstall
    '';

    meta = meta // {
      description = "mhpc formatting check";
    };
  };
in
{
  inherit mhpc tests format formatCheck;
}
