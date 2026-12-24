#!/bin/sh
# Fails when MuPDF or SDL3 has a newer release than the one pinned in
# build-deps.sh, so that security fixes are not missed.
set -eu
cd "$(dirname "$0")/.."
latest() { # latest <repository> <tag pattern> <prefix to remove>
	git ls-remote --tags --refs "https://github.com/$1" | sed 's|.*refs/tags/||' | grep -E "$2" | sed "s/^$3//" | sort -V | tail -1
}
stale=0
report() { # report <name> <pinned> <latest>
	[ -n "$3" ] || { echo "$1: could not list releases"; stale=1; return; }
	if [ "$2" = "$3" ]; then echo "$1 $2 is current"; else echo "$1: pinned $2, latest $3"; stale=1; fi
}
pinned() { sed -n "s/^$1=//p" scripts/build-deps.sh; }
report MuPDF "$(pinned MUPDF_VERSION)" "$(latest ArtifexSoftware/mupdf '^[0-9]+\.[0-9]+\.[0-9]+$' '')"
# SDL gives stable releases even minor numbers.
report SDL3 "$(pinned SDL_VERSION)" "$(latest libsdl-org/SDL '^release-3\.[0-9]*[02468]\.[0-9]+$' release-)"
exit $stale
