#!/bin/sh
# Turns build/pagemoth, built with BUNDLED=1, into the files a release carries.
#
#   scripts/package.sh            writes to dist/
#
# Linux: a .tar.gz and a .deb. macOS: a .zip and a .dmg holding Pagemoth.app.
# Windows (from an MSYS2 shell, with NSIS): a .zip and a setup .exe.
#
# Also on Windows, dist/store/ gets the files of the Microsoft Store package,
# for makeappx. MSIX_NAME, MSIX_PUBLISHER and MSIX_PUBLISHER_NAME are the values
# Partner Center gives; without them the package only proves that it packs.
set -eu
cd "$(dirname "$0")/.."
version=$(cat VERSION)
rm -rf dist
mkdir -p dist

# The binary statically links these, so their licences travel with it.
licences() {
	mkdir -p "$1"
	cp LICENSE "$1/LICENSE-pagemoth.txt"
	cp assets/Inter-LICENSE.txt "$1/"
	cp deps/prefix/share/licenses/pagemoth-deps/* "$1/"
}

case $(uname -s) in
Linux)
	arch=$(uname -m)
	name=pagemoth-$version-linux-$arch
	root=dist/stage/$name
	make -s BUNDLED=1 install DESTDIR="$PWD/$root" PREFIX=/usr
	strip "$root/usr/bin/pagemoth"
	licences "$root/usr/share/doc/pagemoth"
	cp README.md "$root/"
	tar -C dist/stage -czf "dist/$name.tar.gz" "$name"
	if command -v dpkg-deb >/dev/null; then
		rm "$root/README.md"
		mkdir -p "$root/DEBIAN"
		cat >"$root/DEBIAN/control" <<CONTROL
Package: pagemoth
Version: $version
Architecture: $(dpkg --print-architecture)
Maintainer: Pagemoth contributors <noreply@github.com>
Depends: libc6 (>= 2.35), libgl1, libegl1
Recommends: libwayland-client0, libxkbcommon0, libx11-6, libxext6, libxcursor1, libxi6, libxrandr2, libdbus-1-3, curl
Section: text
Priority: optional
Homepage: https://github.com/txtyash/pagemoth
Description: quiet, keyboard-driven PDF reader
CONTROL
		dpkg-deb --root-owner-group --build "$root" "dist/$name.deb" >/dev/null
	fi
	;;
Darwin)
	name=pagemoth-$version-macos-$(uname -m)
	app=dist/stage/Pagemoth.app
	mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
	cp build/pagemoth "$app/Contents/MacOS/"
	strip "$app/Contents/MacOS/pagemoth"
	sed "s/@VERSION@/$version/g" data/macos/Info.plist >"$app/Contents/Info.plist"
	cp data/macos/pagemoth.icns "$app/Contents/Resources/"
	licences "$app/Contents/Resources/licences"
	# An ad-hoc signature: Apple silicon refuses to run unsigned code.
	codesign --force --sign - "$app"
	codesign --verify --strict "$app"
	ditto -c -k --keepParent "$app" "dist/$name.zip"
	ln -s /Applications dist/stage/Applications
	hdiutil create -quiet -volname Pagemoth -srcfolder dist/stage -ov -format UDZO "dist/$name.dmg"
	;;
MINGW* | MSYS*)
	name=pagemoth-$version-windows-x86_64
	root=dist/stage/$name
	mkdir -p "$root"
	cp build/pagemoth.exe "$root/"
	strip "$root/pagemoth.exe"
	cp README.md data/config.example "$root/"
	licences "$root/licences"
	(cd dist/stage && zip -qr "../$name.zip" "$name")
	makensis -V2 -INPUTCHARSET UTF8 -DVERSION="$version" -DSOURCE="$(cygpath -w "$PWD/$root")" \
		-DOUTFILE="$(cygpath -w "$PWD/dist/$name-setup.exe")" data/windows/pagemoth.nsi
	store=dist/store
	mkdir -p "$store/logos"
	cp -r "$root/pagemoth.exe" "$root/licences" "$store/"
	cp data/windows/logos/*.png "$store/logos/"
	# The Store takes no version that starts with 0: its 1.2.0 is our 0.2.0.
	store_version=$((${version%%.*} + 1)).${version#*.}
	# For XML, then for the replacement side of sed.
	value() { printf '%s' "$1" | sed -e 's/&/\&amp;/g; s/</\&lt;/g; s/>/\&gt;/g; s/"/\&quot;/g' -e 's/[\&|]/\\&/g'; }
	sed -e "s|@VERSION@|$store_version|" -e "s|@NAME@|$(value "${MSIX_NAME:-Pagemoth}")|" \
		-e "s|@PUBLISHER@|$(value "${MSIX_PUBLISHER:-CN=Pagemoth}")|" \
		-e "s|@PUBLISHER_NAME@|$(value "${MSIX_PUBLISHER_NAME:-Pagemoth contributors}")|" \
		data/windows/AppxManifest.xml >"$store/AppxManifest.xml"
	;;
*)
	echo "package.sh: unknown system $(uname -s)" >&2
	exit 1
	;;
esac
rm -rf dist/stage
ls -l dist
