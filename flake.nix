{
  description = "Meltdown - a UCI chess engine";

  inputs = {
    nixpkgs.url = "https://channels.nixos.org/nixos-unstable/nixexprs.tar.xz";

    # the meltune binary (tuner/scripts) - keep it on the same version as subprojects/meltune.wrap,
    # so 'meltune export' in the engine and the binary match. TODO: the v0.2.0 tag once it's released
    meltune.url = "github:hansbinderup/meltune/0d0496014103814a712ced96040f79c612895512";
    meltune.inputs.nixpkgs.follows = "nixpkgs";
  };

  outputs = { self, nixpkgs, meltune }:
    let
      # linux only - windows builds (mingw) stay in the docker image
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});

      # the datagen tool (datagen/): meltdown-datagen run|stats|merge
      datagen = pkgs: pkgs.python3Packages.buildPythonApplication {
        pname = "meltdown-datagen";
        version = "0.1.0";
        pyproject = true;
        src = ./datagen;
        build-system = [ pkgs.python3Packages.setuptools ];
        dependencies = [ pkgs.python3Packages.rich ];
      };

      # the SPRT dashboard (tests/fastchess/dashboard/): meltdown-sprt [results file]
      sprt = pkgs: pkgs.python3Packages.buildPythonApplication {
        pname = "meltdown-sprt";
        version = "0.1.0";
        pyproject = true;
        src = ./tests/fastchess/dashboard;
        build-system = [ pkgs.python3Packages.setuptools ];
        dependencies = [ pkgs.python3Packages.rich ];
      };
    in
    {
      packages = forAllSystems (pkgs: {
        meltdown-datagen = datagen pkgs;
        meltdown-sprt = sprt pkgs;
      });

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
              pkgs.git # the fathom and meltune wraps are fetched with git
              llvm.lld
              llvm.bintools # llvm-ar, llvm-strip
              llvm.clang-tools # clang-format (ninja clang-format) and clangd
              pkgs.gdb
              # rich for running the datagen tool from source: cd datagen && python -m meltdown_datagen
              (pkgs.python3.withPackages (ps: [ ps.rich ]))
              (datagen pkgs) # meltdown-datagen on the PATH
              (sprt pkgs) # meltdown-sprt on the PATH
              pkgs.fastchess
              pkgs.jq # tests/fastchess/run-sprt.sh
              meltune.packages.${pkgs.stdenv.hostPlatform.system}.default # tuner/scripts: meltune tune|spsa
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
