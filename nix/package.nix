{
  lib,
  stdenv,
  pkg-config,
  sdl3,
  mupdf,
}:

stdenv.mkDerivation {
  pname = "pagemoth";
  version = "0.1.0";

  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [
      ../Makefile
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

  makeFlags = [ "PREFIX=${placeholder "out"}" ];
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
