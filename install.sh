#!/bin/sh
# Installs pagemoth for the current user, or everywhere with --system.
set -eu
cd "$(dirname "$0")"

usage() {
	cat <<'USAGE'
Usage: ./install.sh [options]

  --system      install to /usr/local instead of ~/.local (asks for sudo)
  --default     also make pagemoth the default PDF reader
  --uninstall   remove pagemoth again (reading history is kept)
  --no-nix      build with the system's compiler even when Nix is present
USAGE
}

prefix=$HOME/.local sudo='' default=no remove=no nix=yes
for arg; do
	case $arg in
		--system) prefix=/usr/local sudo=sudo ;;
		--default) default=yes ;;
		--uninstall) remove=yes ;;
		--no-nix) nix=no ;;
		-h | --help) usage; exit 0 ;;
		*) usage >&2; exit 2 ;;
	esac
done
[ "$(id -u)" = 0 ] && sudo=''
have() { command -v "$1" >/dev/null 2>&1; }
say() { printf '%s\n' "$*"; }
flakes='--extra-experimental-features nix-command --extra-experimental-features flakes'

use_nix=no
if [ "$nix" = yes ] && [ "$prefix" != /usr/local ] && have nix; then
	# On NixOS always; elsewhere only when SDL3 and MuPDF are missing.
	if [ -e /etc/NIXOS ] || ! pkg-config --exists sdl3 2>/dev/null; then use_nix=yes; fi
fi

refresh() {
	if have update-desktop-database; then $sudo update-desktop-database -q "$prefix/share/applications" 2>/dev/null || :; fi
	if have gtk-update-icon-cache; then $sudo gtk-update-icon-cache -qtf "$prefix/share/icons/hicolor" 2>/dev/null || :; fi
}

if [ "$remove" = yes ]; then
	# shellcheck disable=SC2086
	if [ "$use_nix" = yes ]; then nix $flakes profile remove pagemoth; else $sudo make -s uninstall PREFIX="$prefix"; refresh; fi
	say "Removed. Your reading history stays in ~/.local/state/pagemoth."
	exit 0
fi

if [ "$use_nix" = yes ]; then
	say "Installing with Nix into your profile..."
	# shellcheck disable=SC2086
	nix $flakes profile install "path:$PWD"
else
	missing=''
	have make || missing="$missing make"
	have cc || missing="$missing C-compiler"
	have pkg-config || missing="$missing pkg-config"
	if have pkg-config && ! pkg-config --exists sdl3; then missing="$missing SDL3"; fi
	# shellcheck disable=SC2046
	if have cc && ! printf '#include <mupdf/fitz.h>\nint main(void){return 0;}\n' |
		cc $(pkg-config --cflags mupdf 2>/dev/null) -x c -fsyntax-only - 2>/dev/null; then missing="$missing MuPDF"; fi
	if [ -n "$missing" ]; then
		say "Missing:$missing"
		say ""
		say "Install the development packages for SDL3 and MuPDF with your package"
		say "manager, or install Nix and run this script again."
		exit 1
	fi
	make
	$sudo make -s install PREFIX="$prefix"
	refresh
	case ":$PATH:" in
		*":$prefix/bin:"*) ;;
		*)
			# Launchers may not know this folder either: give them the full path.
			$sudo sed -i.bak "s|^Exec=pagemoth|Exec=$prefix/bin/pagemoth|; s|^TryExec=pagemoth|TryExec=$prefix/bin/pagemoth|" "$prefix/share/applications/pagemoth.desktop"
			$sudo rm -f "$prefix/share/applications/pagemoth.desktop.bak"
			say "Note: $prefix/bin is not in your PATH. Add it to run pagemoth from a terminal."
			;;
	esac
fi

if [ "$default" = yes ]; then
	if have xdg-mime; then xdg-mime default pagemoth.desktop application/pdf && say "pagemoth now opens PDF files."
	else say "xdg-mime was not found, so the default reader was not changed."; fi
fi
say "Installed. Try: pagemoth file.pdf"
