# Dependency listing for mcp-hpc (see misc/PACKAGING_GUIDELINES.md).
#
# External dependencies are taken from the selected nixpkgs collection, except
# dojio / kiwaii / tailpeer which are not part of nixpkgs: each is built by its
# own repository's Nix recipe and only the resulting package is consumed here.
# The Nix build provides them through flake inputs (or the caller passes them),
# and this file only falls back to fetching when they are missing.
#
# The pinned nixpkgs revision below is the default for non-flake consumers; a
# `nixpkgs` passed in the lambda (flake input or path) takes precedence, and an
# already imported `pkgs` set is used as-is so the caller's overlays and
# configuration are preserved.
{
  nixpkgs ? builtins.fetchTarball {
    # nixpkgs-unstable, the revision locked by flake.nix
    url = "https://github.com/NixOS/nixpkgs/archive/d9479961b0aad699cf4ab2f6b5b4d8751dabeaea.tar.gz";
    sha256 = "sha256-HunDlGCH5bjca3BHwRWYAEysLtHazGhqteeKXWH04Pk=";
  },
  system ? builtins.currentSystem,
  pkgs ? import nixpkgs {
    inherit system;
    config.allowUnfreePredicate = pkg: (pkg.pname or "") == "dojio";
  },
  # pre-built derivations; flake.nix passes them from the flake inputs
  dojio ? null,
  kiwaii ? null,
  tailpeer ? null,
}:
let
  inherit (pkgs) lib;

  dojio_src = builtins.fetchTarball {
    url = "https://github.com/radiostreams/dojio/archive/cbf4af2a45a36a8b5e6c9bef021bc1eaf8c171e6.tar.gz";
    sha256 = "sha256-Il+9+D1krh7hxxYEAQCOpjU9ibIuD7AgHgLrwzd5uRE=";
  };

  kiwaii_src = builtins.fetchTarball {
    url = "https://github.com/adevress/kiwaii/archive/708f257eec5ce704af05894cdf63fefa49cf08a4.tar.gz";
    sha256 = "sha256-ti2+9fX2WdmPrptIJj3gRP19oD/735CvLLCIg9WDbz4=";
  };

  resolved_dojio =
    if dojio != null then
      dojio
    else if pkgs ? dojio then
      pkgs.dojio
    else
      (import dojio_src { inherit system pkgs; }).dojio;

  resolved_kiwaii =
    if kiwaii != null then
      kiwaii
    else if pkgs ? kiwaii then
      pkgs.kiwaii
    else
      let
        kiwaii_deps = import "${kiwaii_src}/dependencies.nix" {
          inherit system pkgs;
          dojio = resolved_dojio;
        };
      in
      pkgs.callPackage "${kiwaii_src}/package.nix" (builtins.removeAttrs kiwaii_deps [ "pkgs" ]);

  resolved_tailpeer =
    if tailpeer != null then
      tailpeer
    else if pkgs ? tailpeer then
      pkgs.tailpeer
    else
      throw "dependencies.nix: tailpeer must be passed (its packaging split is not on github:adevress/tailpeer master yet)";
in
{
  inherit pkgs;

  # Only the dependencies that are not already provided by `pkgs` (or were
  # explicitly overridden by the caller / flake inputs).
  extra_deps = {
    dojio = resolved_dojio;
    kiwaii = resolved_kiwaii;
    tailpeer = resolved_tailpeer;
  }
  // lib.optionalAttrs (!(pkgs ? simdjson)) { simdjson = pkgs.simdjson; };
}
