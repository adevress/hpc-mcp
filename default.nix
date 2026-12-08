# Non-flake entry point for mcp-hpc (see misc/PACKAGING_GUIDELINES.md).
#
#   nix-build ./default.nix                 # libmhpc + the `mhpc` CLI
#   nix-build ./default.nix -A tests        # build & run the ctest suite
#   nix-build ./default.nix -A format       # formatted copy of the sources
#   nix-build ./default.nix -A formatCheck  # fail if sources need formatting
#   nix-shell ./default.nix                 # development shell
#
# It returns the union of the nixpkgs package collection resolved by
# `dependencies.nix` with the locally defined mhpc targets added on top
# (inheritance), so every nixpkgs package stays reachable from the same entry
# point and mhpc is only built when named explicitly.
{
  nixpkgs ? null,
  system ? builtins.currentSystem,
  pkgs ? null,
  # pre-built derivations produced by their own repository's Nix recipe
  # (flake.nix passes them); when omitted they are resolved by dependencies.nix
  dojio ? null,
  kiwaii ? null,
  tailpeer ? null,
}:
let
  args = {
    inherit system;
  }
  // (if nixpkgs == null then { } else { inherit nixpkgs; })
  // (if pkgs == null then { } else { inherit pkgs; })
  // (if dojio == null then { } else { inherit dojio; })
  // (if kiwaii == null then { } else { inherit kiwaii; })
  // (if tailpeer == null then { } else { inherit tailpeer; });

  dependencies = import ./dependencies.nix args;
  deps_pkgs = dependencies.pkgs;

  targets = deps_pkgs.callPackage ./package.nix dependencies.extra_deps;

  # Development shell: external dependencies come from `inputsFrom`, so
  # pkg-config and CMake find them, and the embedded FetchContent dependencies
  # are pointed at their nixpkgs source trees so a plain configure works offline.
  devShell = deps_pkgs.mkShell {
    name = "mhpc";

    inputsFrom = [ targets.mhpc ];

    packages = with deps_pkgs; [
      git
      clang-tools
      bubblewrap
    ];

    env = {
      FETCHCONTENT_SOURCE_DIR_CXXOPTS = toString deps_pkgs.cxxopts.src;
      FETCHCONTENT_SOURCE_DIR_DOCTEST = toString deps_pkgs.doctest.src;
      FETCHCONTENT_SOURCE_DIR_NANOBENCH = toString deps_pkgs.nanobench.src;
    };

    shellHook = ''
      echo "mhpc dev shell: cmake -G Ninja -B build-agent . && ninja -C build-agent"
    '';
  };
in
deps_pkgs
// targets
// {
  inherit devShell;
  shell = devShell;
}
