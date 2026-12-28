#!/bin/sh
# Builds pinned, static MuPDF and SDL3 into deps/prefix, the same way on Linux,
# macOS and Windows (MSYS2). Release binaries are linked against these, so they
# do not depend on what the user's system happens to have installed.
#
# MUPDF_SRC and SDL_TARBALL can point at sources that were already downloaded.
set -eu
cd "$(dirname "$0")/.."

MUPDF_VERSION=1.28.7
MUPDF_COMMIT=7f219ad862f17bb33eb1f4f716a8c03c1b588d9e
SDL_VERSION=3.4.22
SDL_SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
# English for text recognition, as published by the Tesseract.js project.
OCR_DATA_SHA256=c9bddf2e2f0a214ac7918f3f4a3caf45e09ce8674fe26662ae7787ac8927f7bb
# The dictionary: Open English WordNet, in the WordNet file format (CC-BY 4.0).
DICT_SHA256=12ce54dd051b9420353f6c4ea74b34c736e23c8233d6d0bbd75407526f1fc732

root=$PWD/deps
prefix=$root/prefix
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
stamp="$prefix/.built-$MUPDF_VERSION-$SDL_VERSION-ocr-dict-audio"
[ -e "$stamp" ] && { echo "deps: up to date"; exit 0; }
mkdir -p "$root/src" "$prefix"

sha256() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }

mupdf=${MUPDF_SRC:-$root/src/mupdf}
if [ ! -e "$mupdf/Makefile" ]; then
	git clone --depth 1 --branch "$MUPDF_VERSION" --recurse-submodules --shallow-submodules \
		https://github.com/ArtifexSoftware/mupdf "$mupdf"
fi
[ "$(git -C "$mupdf" rev-parse HEAD)" = "$MUPDF_COMMIT" ] || { echo "deps: MuPDF is not at the pinned commit" >&2; exit 1; }

tarball=${SDL_TARBALL:-$root/src/SDL3-$SDL_VERSION.tar.gz}
[ -e "$tarball" ] || curl -fsSL -o "$tarball" \
	"https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL3-$SDL_VERSION.tar.gz"
[ "$(sha256 "$tarball")" = "$SDL_SHA256" ] || { echo "deps: SDL3 checksum mismatch" >&2; exit 1; }
rm -rf "$root/src/SDL3-$SDL_VERSION"
tar -xzf "$tarball" -C "$root/src"

cmake -S "$root/src/SDL3-$SDL_VERSION" -B "$root/build-sdl" -DCMAKE_BUILD_TYPE=Release \
	-DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
	-DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_AUDIO=ON -DSDL_CAMERA=OFF
cmake --build "$root/build-sdl" --config Release --parallel "$jobs"
cmake --install "$root/build-sdl" --config Release

# MinGW defines the MSVC macro that makes MuPDF assume SSE 4.1, without the
# compiler being allowed to use it. Build it the way Linux does.
xcflags=
out=$root/build-mupdf
case $(uname -s) in
MINGW* | MSYS*)
	xcflags=-DARCH_HAS_SSE=0
	# The archiver gets its long list of objects from a file, where MSYS does
	# not translate /d/... paths for it: keep them relative.
	out=$(realpath -m --relative-to="$mupdf" "$out")
	;;
esac

# Only the libraries: no viewer, no tools. Text recognition is Tesseract,
# from the copy that comes with MuPDF.
make -C "$mupdf" -j "$jobs" build=release HAVE_X11=no HAVE_GLUT=no shared=no \
	OUT="$out" prefix="$prefix" XCFLAGS="$xcflags" \
	USE_TESSERACT=yes USE_SYSTEM_TESSERACT=no USE_SYSTEM_LEPTONICA=no install-libs

data=$root/src/eng.tgz
[ -e "$data" ] || curl -fsSL -o "$data" https://registry.npmjs.org/@tesseract.js-data/eng/-/eng-1.0.0.tgz
[ "$(sha256 "$data")" = "$OCR_DATA_SHA256" ] || { echo "deps: language data checksum mismatch" >&2; exit 1; }
mkdir -p "$prefix/share/tessdata"
tar -xzOf "$data" package/4.0.0_best_int/eng.traineddata.gz | gzip -d >"$prefix/share/tessdata/eng.traineddata"

dict=$root/src/oewn2024.zip
[ -e "$dict" ] || curl -fsSL -o "$dict" https://github.com/globalwordnet/english-wordnet/releases/download/2024-edition/english-wordnet-2024.zip
[ "$(sha256 "$dict")" = "$DICT_SHA256" ] || { echo "deps: dictionary checksum mismatch" >&2; exit 1; }
mkdir -p "$prefix/share/dict"
cp "$dict" "$prefix/share/dict/oewn2024.zip"

# Packaging ships these next to the binaries that link them.
mkdir -p "$prefix/share/licenses/pagemoth-deps"
cp "$mupdf/COPYING" "$prefix/share/licenses/pagemoth-deps/MuPDF-COPYING.txt"
cp "$mupdf/thirdparty/tesseract/LICENSE" "$prefix/share/licenses/pagemoth-deps/Tesseract-LICENSE.txt"
cp "$mupdf/thirdparty/leptonica/leptonica-license.txt" "$prefix/share/licenses/pagemoth-deps/Leptonica-LICENSE.txt"
cp "$root/src/SDL3-$SDL_VERSION/LICENSE.txt" "$prefix/share/licenses/pagemoth-deps/SDL3-LICENSE.txt"
cat >"$prefix/share/licenses/pagemoth-deps/OpenEnglishWordNet-LICENSE.txt" <<'EOF'
The dictionary is Open English WordNet 2024, https://en-word.net, by the Open
English WordNet team, used unchanged under Creative Commons Attribution 4.0:
https://creativecommons.org/licenses/by/4.0/
It is derived from Princeton WordNet, Copyright Princeton University.
EOF

touch "$stamp"
echo "deps: built into $prefix"
