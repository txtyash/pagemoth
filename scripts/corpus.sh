#!/bin/sh
# Opens every document in a folder, one after another, in a real window driven
# with --command: its first, middle and last pages, their text, and a selected
# word. Lists those that crash it, stall it or will not open.
#   scripts/corpus.sh FOLDER [build/pagemoth]
# It has settings and history of its own, so nothing is remembered and no word
# is sent anywhere. Ends with 1 if anything crashed or stalled.
set -eu
[ $# -ge 1 ] && [ -d "$1" ] || { echo "usage: scripts/corpus.sh FOLDER [pagemoth]" >&2; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
docs=$(cd "$1" && pwd)
app=${2:-$root/build/pagemoth}
[ -x "$app" ] || { echo "corpus: no program at $app (make first)" >&2; exit 2; }
app=$(cd "$(dirname "$app")" && pwd)/$(basename "$app")
wait_for=${CORPUS_TIMEOUT:-30} # seconds for one answer or one document
work=$(mktemp -d)
window="" # what was started, which may be xvfb-run
app_pid="" # pagemoth itself
stop() {
	[ -n "$app_pid" ] || app_pid=$(cat "$work/pid" 2>/dev/null) || true
	if [ -n "$app_pid" ]; then
		kill -9 "$app_pid" 2>/dev/null || true
	else
		[ -z "$window" ] || kill "$window" 2>/dev/null || true # it never got as far as the program
	fi
	# xvfb-run then ends by itself, and takes its display with it
	[ -z "$window" ] || wait "$window" 2>/dev/null || true
	window="" app_pid=""
	rm -f "$work/s" "$work/pid"
}
finish() {
	stop
	rm -rf "$work"
}
trap finish EXIT
trap 'exit 130' INT TERM

mkdir -p "$work/home/config/pagemoth"
# after a crash it starts again: not with the document that crashed it
echo "restore = no" >"$work/home/config/pagemoth/config"
export HOME="$work/home" XDG_STATE_HOME="$work/home/state" XDG_CONFIG_HOME="$work/home/config"
export PAGEMOTH_SOCKET="$work/s"
wrap=""
if [ -z "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && [ "$(uname -s)" = Linux ]; then
	wrap="xvfb-run -a -s '-screen 0 1280x900x24'"
	export LIBGL_ALWAYS_SOFTWARE=1
fi

# ask REQUEST: the answer in $reply, or nothing if none came in time
ask() {
	reply=$(perl -e 'alarm shift; exec @ARGV' "$wait_for" "$app" --command "$1" 2>/dev/null) || true
}
alive() { [ -n "$app_pid" ] && kill -0 "$app_pid" 2>/dev/null; }
start() {
	# the program's own pid: killing xvfb-run would leave it running
	eval "$wrap sh -c 'echo \$\$ >\"\$1\"; exec \"\$2\" --foreground --remote' sh \"\$work/pid\" \"\$app\"" >"$work/log" 2>&1 &
	window=$!
	for _ in $(seq 1 100); do
		[ -s "$work/pid" ] && break
		sleep 0.1
	done
	app_pid=$(cat "$work/pid" 2>/dev/null) || true
	for _ in $(seq 1 100); do
		ask state
		[ -n "$reply" ] && return 0
		alive || break
		sleep 0.2
	done
	echo "corpus: the program does not start:" >&2
	sed 's/^/    /' "$work/log" >&2
	exit 2
}
# settle REQUEST: asked again while the window is still reading
settle() {
	limit=$(($(date +%s) + wait_for))
	while :; do
		ask "$1"
		case $reply in
		*'"state":"opening"'* | *'text is not ready yet'*) ;;
		*) return 0 ;;
		esac
		[ "$(date +%s)" -lt "$limit" ] || { reply=""; return 0; }
		sleep 0.1
	done
}

# try FILE: sets $verdict
try() {
	verdict=ok
	settle "open $1"
	case $reply in
	'') verdict=silent; return ;;
	*'"state":"locked"'*) verdict=locked; return ;;
	*'"state":"ready"'*) ;;
	*) verdict=failed; return ;;
	esac
	pages=$(printf '%s' "$reply" | sed -n 's/.*"pages":\([0-9]*\).*/\1/p')
	for page in 1 $(((${pages:-1} + 1) / 2)) "${pages:-1}"; do
		settle "goto $page"
		[ -n "$reply" ] || { verdict=silent; return; }
		settle text
		[ -n "$reply" ] || { verdict=silent; return; }
		word=$(printf '%s' "$reply" | sed -n 's/.*"text":"[^A-Za-z]*\([A-Za-z]\{0,39\}\).*/\1/p')
		[ -z "$word" ] || settle "select $word"
		[ -n "$reply" ] || { verdict=silent; return; }
	done
	for command in zoom-in zoom-out close-tab; do
		settle "$command"
		[ -n "$reply" ] || { verdict=silent; return; }
	done
}

find "$docs" -type f \( -iname '*.pdf' -o -iname '*.epub' -o -iname '*.cbz' -o -iname '*.xps' \) | sort >"$work/list"
total=0 bad=0 unopened=0
while IFS= read -r file; do
	total=$((total + 1))
	alive || { stop; start; }
	try "$file"
	sleep 0.2 # a crash just after the last answer is this document's
	if ! alive; then
		verdict=crashed
	elif [ "$verdict" = silent ]; then
		verdict=stalled
	fi
	case $verdict in
	ok) continue ;;
	crashed | stalled)
		bad=$((bad + 1))
		echo "$verdict: $file"
		tail -n 5 "$work/log" | sed 's/^/    /'
		stop
		;;
	*)
		unopened=$((unopened + 1))
		echo "$verdict: $file"
		ask close-tab
		;;
	esac
done <"$work/list"
ask quit
echo "corpus: $total documents, $bad crashed or stalled, $unopened did not open"
[ "$bad" -eq 0 ]
