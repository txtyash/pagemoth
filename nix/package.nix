{
  lib,
  stdenv,
  pkg-config,
  sdl3,
  mupdf,
  fetchurl,
}:

let
  # The same file, and the same checksum, as scripts/build-deps.sh.
  dictionary = fetchurl {
    url = "https://github.com/globalwordnet/english-wordnet/releases/download/2024-edition/english-wordnet-2024.zip";
    sha256 = "12ce54dd051b9420353f6c4ea74b34c736e23c8233d6d0bbd75407526f1fc732";
  };
in

stdenv.mkDerivation {
  pname = "pagemoth";
  version = lib.strings.trim (builtins.readFile ../VERSION);

  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [
      ../Makefile
      ../VERSION
      ../src
      ../assets
      ../data
      ../tests
    ];
  };

  strictDeps = true;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    sdl3
    mupdf
  ];

  makeFlags = [
    "PREFIX=${placeholder "out"}"
    "DICT_ZIP=${dictionary}"
  ];
  enableParallelBuilding = true;
  doCheck = true;
  checkTarget = "check";

  meta = {
    description = "Quiet, keyboard-driven PDF reader";
    license = lib.licenses.agpl3Plus;
    mainProgram = "pagemoth";
    platforms = lib.platforms.unix;
  };
}
