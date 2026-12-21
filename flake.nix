{
  description = "CUPS driver for the Westinghouse WHTP203e thermal label printer";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      packages = forAllSystems (pkgs: {
        whtp203e-cups = pkgs.callPackage ./packaging/nix/package.nix { };
        default = self.packages.${pkgs.stdenv.hostPlatform.system}.whtp203e-cups;
      });

      checks = forAllSystems (pkgs: {
        whtp203e-cups = self.packages.${pkgs.stdenv.hostPlatform.system}.whtp203e-cups;
      });

      overlays.default = final: prev: {
        whtp203e-cups = final.callPackage ./packaging/nix/package.nix { };
      };

      # Adds the driver to CUPS; enable printing with services.printing.enable.
      nixosModules.default =
        { pkgs, ... }:
        {
          services.printing.drivers = [ self.packages.${pkgs.stdenv.hostPlatform.system}.whtp203e-cups ];
        };
    };
}
