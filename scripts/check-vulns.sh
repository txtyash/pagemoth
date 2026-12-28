#!/bin/sh
# Asks the OSV database about the exact commits of the pinned libraries. Fails
# when it knows of a vulnerability that is not in scripts/vulns-seen.txt: put an
# id there, with why, once it has been looked into. Needs curl, jq and git.
set -eu
cd "$(dirname "$0")/.."
OSV_URL=${OSV_URL:-https://api.osv.dev/v1/query}

pin() { sed -n "s/^$1=//p" scripts/build-deps.sh; }
mupdf=$(pin MUPDF_COMMIT)
sdl_version=$(pin SDL_VERSION)
# SDL is pinned by its release's checksum: find the commit of that release.
sdl=${SDL_COMMIT:-$(git ls-remote https://github.com/libsdl-org/SDL "refs/tags/release-$sdl_version" "refs/tags/release-$sdl_version^{}" |
	tail -1 | cut -f1)}
[ -n "$mupdf" ] && [ -n "$sdl" ] || { echo "check-vulns: cannot tell which commits are pinned" >&2; exit 2; }

found=0
for dep in "MuPDF $mupdf" "SDL $sdl"; do
	name=${dep% *} commit=${dep#* }
	# A request that fails must not read as "nothing known".
	answer=$(curl -fsS --retry 3 -d "{\"commit\":\"$commit\"}" "$OSV_URL")
	ids=$(printf '%s' "$answer" | jq -r '.vulns[]?.id')
	for id in $ids; do
		if grep -qw "^$id" scripts/vulns-seen.txt; then continue; fi
		echo "$name: $id  https://osv.dev/vulnerability/$id"
		found=1
	done
	[ -n "$ids" ] || echo "$name: nothing known"
done
exit "$found"
