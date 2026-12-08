{
  description = "mcp-hpc — attended twin-process HPC cluster control over MCP and tailpeer";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

    # dojio main with the UDP send_to/recv_from extensions tailpeer relies on.
    dojio = {
      url = "github:radiostreams/dojio/cbf4af2a45a36a8b5e6c9bef021bc1eaf8c171e6";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # kiwaii packaging branch: async HTTP/DNS library on top of dojio.
    kiwaii = {
      url = "github:adevress/kiwaii/708f257eec5ce704af05894cdf63fefa49cf08a4";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.dojio.follows = "dojio";
    };

    # tailpeer's PACKAGING_GUIDELINES split (dependencies.nix + flake inputs) is
    # still on the local integration branch; switch to
    #   github:adevress/tailpeer/<rev>
    # once that branch is pushed upstream.
    tailpeer = {
      url = "path:/home/devresse/workspace/tailpeer";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.dojio.follows = "dojio";
      inputs.kiwaii.follows = "kiwaii";
    };
  };

  outputs =
    {
      self,
      nixpkgs,
      dojio,
      kiwaii,
      tailpeer,
    }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f system);

      packagesFor =
        system:
        import ./default.nix {
          inherit system;
          pkgs = import nixpkgs {
            inherit system;
            config.allowUnfreePredicate = pkg: (pkg.pname or "") == "dojio";
          };
          dojio = dojio.packages.${system}.dojio;
          kiwaii = kiwaii.packages.${system}.kiwaii;
          tailpeer = tailpeer.packages.${system}.tailpeer;
        };

      variants =
        system:
        let
          all = packagesFor system;
          base = all.mhpc;
          clang = all.llvmPackages.stdenv;
        in
        {
          mhpc = base;
          default = base;
          tests = all.tests;
          format = all.format;
          formatCheck = all.formatCheck;

          mhpc-clang = base.override {
            stdenv = clang;
            mhpc_lto = false;
          };
          mhpc-address-sanitizer = base.override {
            stdenv = clang;
            mhpc_sanitizer_address = true;
          };
          mhpc-undefined-sanitizer = base.override {
            stdenv = clang;
            mhpc_sanitizer_undefined = true;
          };
        };
    in
    {
      packages = forAllSystems variants;
      checks = forAllSystems (system: {
        inherit (variants system) tests formatCheck;
      });
      devShells = forAllSystems (system: {
        default = (packagesFor system).devShell;
      });
      formatter = forAllSystems (system: nixpkgs.legacyPackages.${system}.nixfmt-rfc-style);
    };
}
