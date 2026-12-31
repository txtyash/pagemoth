#!/bin/sh
# Drives a real window from outside, with --command and --mcp.
#   tests/remote.sh build/pagemoth
set -eu
cd "$(dirname "$0")/.."
app=$PWD/$1
export LSAN_OPTIONS="suppressions=$PWD/tests/lsan.supp:print_suppressions=0"
out=$PWD/build/ui/remote
python=$(command -v python3 || command -v python)
rm -rf "$out"
mkdir -p "$out/home"
"$python" -I tests/ui/make_pdf.py "$out/docs"
wrap=""
case $(uname -s) in
Linux)
	[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] || wrap="xvfb-run -a -s '-screen 0 1280x800x24'"
	export LIBGL_ALWAYS_SOFTWARE=1
	;;
esac
export HOME="$out/home" XDG_STATE_HOME="$out/home/state" XDG_CONFIG_HOME="$out/home/config"
# a socket's path must be short
sockets=$(mktemp -d)
export PAGEMOTH_SOCKET="$sockets/s"
case $(uname -s) in
MINGW* | MSYS*)
	export HOME="$(cygpath -m "$HOME")" XDG_STATE_HOME="$(cygpath -m "$XDG_STATE_HOME")" XDG_CONFIG_HOME="$(cygpath -m "$XDG_CONFIG_HOME")"
	export USERPROFILE="$HOME" APPDATA="$XDG_CONFIG_HOME" LOCALAPPDATA="$XDG_STATE_HOME"
	export PAGEMOTH_SOCKET="$(cygpath -m "$PAGEMOTH_SOCKET")"
	;;
esac
cd "$out"
# A Merriam-Webster key and a curl of our own: a word selected from outside is
# not to be asked of them.
case $(uname -s) in
Linux | Darwin)
	mkdir -p "$out/bin" "$XDG_STATE_HOME/pagemoth"
	cp "$OLDPWD/tests/ui/fake-curl.sh" "$out/bin/curl"
	chmod +x "$out/bin/curl"
	export PATH="$out/bin:$PATH"
	echo testkey-1234 >"$XDG_STATE_HOME/pagemoth/merriam-webster.key"
	;;
esac

fail() {
	echo "FAIL remote: $1"
	sed 's/^/     /' log 2>/dev/null || true
	"$app" --command quit >/dev/null 2>&1 || true
	exit 1
}
# send REQUEST PATTERN: the answer must hold the pattern; asked again while the window reads
send() {
	for _ in $(seq 1 100); do
		reply=$("$app" --command "$1" 2>&1) || true
		case $reply in *'"error":"the page'*'not ready yet"'* | *'"state":"opening"'*) sleep 0.1 ;; *) break ;; esac
	done
	case $reply in *$2*) ;; *) fail "$1 answered: $reply" ;; esac
}

"$app" --command state >/dev/null 2>&1 && fail "answered with no window"
eval "$wrap \"\$app\" --foreground --remote docs/book.pdf" >log 2>&1 &
window=$!
for _ in $(seq 1 100); do
	"$app" --command state >/dev/null 2>&1 && break
	sleep 0.2
done

send state '"ok":true'
send state '"page":1,'
send "goto 3" '"page":3,'
send "goto 999999" 'no such page'
send next-page '"page":4,'
send "goto 1" '"page":1,'
send text 'Chapter 1'
send "select scheduler" '"selection":"scheduler"'
sleep 2 # long enough for the panel of meanings to have asked
[ ! -e "$out/curl-args" ] || fail "a word selected from outside was sent to Merriam-Webster"
send "select scheduleq" 'not found'
send clear '"ok":true'
send delete-page 'person at the window'
send print 'person at the window'
send frobnicate 'no such command'
send "open $out/docs/missing.pdf" 'no such file'

reply=$(printf '%s\n' \
	'{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}' \
	'{"jsonrpc":"2.0","method":"notifications/initialized"}' \
	'{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"go_to_page","arguments":{"page":2}}}' \
	'{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"read_page","arguments":{}}}' | "$app" --mcp)
case $reply in *'"id":2'*'page'*':2,'*'"id":3'*'Chapter 2'*) ;; *) fail "--mcp answered: $reply" ;; esac

send "open //server/share/x.pdf" 'network paths'
send two-pages '"ok":true'
send "goto 4" '"page":4,'
send text 'Chapter 4'
send text 'Chapter 3'
send "goto 1" '"page":1,'
# a page too damaged to draw has no text: said at once, not "not ready yet" for ever
printf '%%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n2 0 obj<</Type/Pages/Kids[3 0 R]/Count 2>>endobj\n3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]>>endobj\ntrailer<</Root 1 0 R/Size 4>>\n' >docs/holed.pdf
holed=$PWD/docs/holed.pdf
case $(uname -s) in MINGW* | MSYS*) holed=$(cygpath -m "$holed") ;; esac
send "open $holed" '"ok":true'
send 'goto 2' '"ok":true'
send text '"ok":true'
send close-tab '"ok":true'
send quit '"ok":true'
wait "$window" || fail "the window ended badly"
[ ! -e "$PAGEMOTH_SOCKET" ] || fail "the socket was left behind"
# a socket removed from under the window does not keep it from quitting
# Windows holds the file while it is in use, so there it cannot be taken away.
case $(uname -s) in
MINGW* | MSYS*) ;;
*)
	eval "$wrap \"\$app\" --foreground --remote docs/book.pdf" >log 2>&1 &
	window=$!
	for _ in $(seq 1 100); do
		"$app" --command state >/dev/null 2>&1 && break
		sleep 0.2
	done
	mv "$PAGEMOTH_SOCKET" "$PAGEMOTH_SOCKET.moved"
	export PAGEMOTH_SOCKET="$PAGEMOTH_SOCKET.moved"
	"$app" --command quit >/dev/null || fail "the moved socket did not answer"
	for _ in $(seq 1 100); do
		kill -0 "$window" 2>/dev/null || break
		sleep 0.1
	done
	kill -0 "$window" 2>/dev/null && { kill "$window"; fail "did not quit"; }
	;;
esac
# nor later, when the person leaves the tab and comes back to those words
case $(uname -s) in
Linux | Darwin)
	printf 'sleep 6000\nkey g\nkey t\nsleep 500\nkey g\nkey T\nsleep 2000\nquit\n' >"$out/back.script"
	eval "$wrap \"\$app\" --foreground --remote --script back.script docs/book.pdf docs/slides.pdf" >log 2>&1 &
	window=$!
	for _ in $(seq 1 100); do
		"$app" --command state >/dev/null 2>&1 && break
		sleep 0.2
	done
	send "select scheduler" '"selection":"scheduler"'
	wait "$window" || fail "the window with a selection ended badly"
	[ ! -e "$out/curl-args" ] || fail "a word selected from outside was sent after another tab was looked at"
	;;
esac
rm -rf "$sockets"
echo "ok   remote"
