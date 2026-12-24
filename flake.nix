{
  description = "Pagemoth, a quiet, keyboard-driven PDF reader";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
        "aarch64-darwin"
      ];
      each = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      packages = each (pkgs: rec {
        pagemoth = pkgs.callPackage ./nix/package.nix { };
        default = pagemoth;
      });

      overlays.default = final: _prev: { pagemoth = final.callPackage ./nix/package.nix { }; };

      homeManagerModules.default = import ./nix/home-manager.nix self;

      devShells = each (pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ self.packages.${pkgs.stdenv.hostPlatform.system}.default ];
          packages = [
            pkgs.clang-tools
            pkgs.gdb
          ];
        };
      });
    };
}
