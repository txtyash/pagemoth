#!/bin/sh
# Runs every tests/ui/*.script against the real program. Each script gets a
# fresh home directory. On Linux without a display it uses xvfb-run.
#
#   tests/ui/run.sh build/pagemoth [script...]
#
# "#later FILE" must turn up after the program has left.
# "#open FILE..." gives the files to open, "#config LINE" a line of the config,
# "#window W H" a window size, for scripts that count on where things are.
# Screenshots land in build/ui/<script>/ for people to look at.
set -u
cd "$(dirname "$0")/../.."
app=$PWD/$1
shift
[ $# -gt 0 ] || set -- tests/ui/*.script
out=$PWD/build/ui
export LSAN_OPTIONS="suppressions=$PWD/tests/lsan.supp:print_suppressions=0"
python=$(command -v python3 || command -v python)
# macOS has no timeout(1) of its own; the script driver stops after a minute anyway.
limit=$(command -v timeout >/dev/null 2>&1 && echo "timeout 630")
wrap=
if [ -z "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && [ "$(uname)" = Linux ]; then
	wrap='xvfb-run -a -s "-screen 0 1280x1024x24"'
fi

# A home of the script's own, so the user's settings and history stay out of it.
isolate() {
	export HOME="$1" XDG_STATE_HOME="$1/state" XDG_CONFIG_HOME="$1/config"
	case $(uname -s) in
		MINGW* | MSYS*)
			export HOME="$(cygpath -m "$1")"
			export USERPROFILE="$HOME" APPDATA="$HOME/config" LOCALAPPDATA="$HOME/state"
			export XDG_STATE_HOME="$HOME/state" XDG_CONFIG_HOME="$HOME/config"
			;;
	esac
}

# What something the program started is still to write.
later() {
	want=$(sed -n 's/^#later //p' "$1" | tr -d '\r')
	[ -n "$want" ] || return 0
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		[ -e "$2/$want" ] && return 0
		sleep 1
	done
	echo "never written: $want" >>"$2/log"
	return 1
}

failed=0
for script; do
	name=$(basename "$script" .script)
	# "#system NAME..." runs a script only where what it tests exists.
	only=$(sed -n 's/^#system //p' "$script" | tr -d '\r')
	case " ${only:-$(uname -s)} " in *" $(uname -s) "*) ;; *) continue ;; esac
	dir=$out/$name
	rm -rf "$dir"
	mkdir -p "$dir/home"
	"$python" -I tests/ui/make_pdf.py "$dir/docs"
	cp "$script" "$dir/test.script"
	mkdir -p "$dir/home/config/pagemoth"
	sed -n 's/^#config //p' "$script" | tr -d '\r' >"$dir/home/config/pagemoth/config"
	mkdir -p "$dir/home/state/pagemoth"
	sed -n '/^#window /p' "$script" | tr -d '\r' >"$dir/home/state/pagemoth/history"
	files=$(sed -n 's/^#open //p' "$script" | tr -d '\r')
	# An lp of our own: it writes down what it was asked to print.
	mkdir -p "$dir/bin"
	# "#printers NAME..." are what CUPS knows of; a "broken" one refuses.
	printers=$(sed -n 's/^#printers //p' "$script" | tr -d '\r')
	cat >"$dir/bin/lp" <<EOF
#!/bin/sh
echo "\$@" >>"$dir/printed"
case "\$*" in *slow*) sleep 3; echo arrived >"$dir/arrived" ;; esac
case "\$*" in *broken*) echo "lp: The printer or class does not exist." >&2; exit 1 ;; esac
EOF
	cat >"$dir/bin/lpstat" <<EOF
#!/bin/sh
case \$1 in
-e) for p in $printers; do echo "\$p"; done ;;
-d) echo "no system default destination" ;;
esac
EOF
	chmod +x "$dir/bin/lp" "$dir/bin/lpstat"
	# A curl of our own, so that no test goes to the network: it answers for
	# Merriam-Webster and writes down what it was given.
	cp tests/ui/fake-curl.sh "$dir/bin/curl"
	chmod +x "$dir/bin/curl"
	# shellcheck disable=SC2086
	if (cd "$dir" && isolate "$dir/home" && export PATH="$dir/bin:$PATH" &&
		eval "$limit $wrap \"\$app\" --theme light --script test.script $files") >"$dir/log" 2>&1 &&
		later "$script" "$dir"; then
		echo "ok   $name"
	else
		echo "FAIL $name (status $?)"
		sed 's/^/     /' "$dir/log"
		failed=1
	fi
done
exit $failed
