{
  description = "Meltdown - a UCI chess engine";

  inputs = {
    nixpkgs.url = "https://channels.nixos.org/nixos-unstable/nixexprs.tar.xz";
  };

  outputs = { self, nixpkgs }:
    let
      # linux only - windows builds (mingw) stay in the docker image
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      devShells = forAllSystems (pkgs:
        let
          # toolchain used by targets/linux-*.txt: clang, lld, llvm-ar and llvm-strip
          llvm = pkgs.llvmPackages_latest;
        in
        {
          # scripts/build.sh, debug.sh, unit_test.sh, tuner/scripts/build.sh and tests/fastchess
          default = pkgs.mkShell.override { stdenv = llvm.stdenv; } {
            packages = [
              pkgs.meson
              pkgs.ninja
              pkgs.pkg-config
              pkgs.git # the fathom wrap is fetched with git
              llvm.lld
              llvm.bintools # llvm-ar, llvm-strip
              llvm.clang-tools # clang-format (ninja clang-format) and clangd
              llvm.openmp # tuner (-Dtuning=true)
              pkgs.gdb
              pkgs.python3
              pkgs.fastchess
              pkgs.jq # tests/fastchess/run-sprt.sh
              pkgs.wget # tuner/scripts/download-training-data.sh
              pkgs.p7zip # 7z for tuner/scripts/download-training-data.sh
            ];

            # the nix cc wrapper adds -D_FORTIFY_SOURCE which warns on -O0 debug builds
            hardeningDisable = [ "fortify" ];

            # the nix cc wrapper drops -march=native unless told otherwise (targets/linux-native.txt)
            NIX_ENFORCE_NO_NATIVE = 0;

            shellHook = ''
              export FASTCHESS="''${FASTCHESS:-$(command -v fastchess)}"
            '';
          };
        });

      formatter = forAllSystems (pkgs: pkgs.nixpkgs-fmt);
    };
}
