#!/bin/sh
# What needs the program run more than once: last time's tabs, record-input
# with scripts/replay.sh, and scripts/corpus.sh.
#   tests/tools.sh build/pagemoth
set -eu
cd "$(dirname "$0")/.."
app=$PWD/$1
root=$PWD
export LSAN_OPTIONS="suppressions=$PWD/tests/lsan.supp:print_suppressions=0"
out=$PWD/build/ui/tools
python=$(command -v python3 || command -v python)
rm -rf "$out"
mkdir -p "$out/home/config/pagemoth" "$out/home/state"
"$python" -I tests/ui/make_pdf.py "$out/docs"
fail() {
	echo "FAIL tools: $1"
	sed 's/^/     /' "$out/log" 2>/dev/null || true
	exit 1
}

# --- started on its own, last time's tabs come back, the same one in front
session() { # SCRIPT [FILE...]
	script=$1
	shift
	(
		export HOME="$out/again" XDG_STATE_HOME="$out/again/state" XDG_CONFIG_HOME="$out/again/config"
		cd "$out"
		eval "${wrap_session:-} \"\$app\" --script $script $*"
	) >"$out/log" 2>&1
}
mkdir -p "$out/again/config/pagemoth" "$out/again/state"
[ "$(uname -s)" != Linux ] || [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] || wrap_session="xvfb-run -a -s '-screen 0 1280x900x24'"
printf 'wait\nexpect tabs 2\nkey g\nkey t\nwait\nquit\n' >"$out/first.script"
printf 'wait\nexpect tabs 2\nkey x\nwait\nexpect tabs 1\nquit\n' >"$out/second.script"
printf 'wait\nexpect tabs 1\nquit\n' >"$out/third.script"
printf 'wait\nexpect tabs 0\nquit\n' >"$out/none.script"
session first.script docs/book.pdf docs/notes.pdf || fail "the first session failed"
grep -q '^#front 1$' "$out/again/state/pagemoth/history" || fail "the tab in front was not saved"
session second.script || fail "last time's tabs did not come back"
session third.script || fail "a closed tab came back"
# a start that never got through opening them does not try again at once
: >"$out/again/state/pagemoth/history.restoring"
session none.script || fail "tabs were opened again after a start that did not finish"
session third.script || fail "tabs did not come back at the start after that"
[ ! -e "$out/again/state/pagemoth/history.restoring" ] || fail "the mark of restoring was left behind"
echo "restore = no" >"$out/again/config/pagemoth/config"

# --- a recording being played asks nothing of Merriam-Webster
case $(uname -s) in
Linux | Darwin)
	mkdir -p "$out/bin"
	cp tests/ui/fake-curl.sh "$out/bin/curl"
	chmod +x "$out/bin/curl"
	echo testkey-1234 >"$out/again/state/pagemoth/merriam-webster.key"
	printf 'at 0.200 kd 25 118 0 0\nat 0.300 ku 25 118 0 0\nat 0.400 kd 8 101 0 0\nat 0.500 ku 8 101 0 0\nat 2.500 ku 8 101 0 0\n' >"$out/asked.script"
	(export PATH="$out/bin:$PATH" && session asked.script docs/book.pdf) || fail "the recording with a key failed"
	[ ! -e "$out/curl-args" ] || fail "a replayed selection was sent to Merriam-Webster"
	;;
esac
session none.script || fail "tabs came back with restore = no"

# --- what is done is written down, without what is typed into a key's field
echo "record-input = yes" >"$out/home/config/pagemoth/config"
cat >"$out/do.script" <<'END'
wait
key /
wait
text scheduler
key Return
wait
key S-;
wait
text webster-key
wait
key Return
wait
text hush-hush-1234
key H
key Escape
wait
key S-g
wait
quit
END
wrap=""
if [ "$(uname -s)" = Linux ]; then
	export LIBGL_ALWAYS_SOFTWARE=1
	[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] || wrap="xvfb-run -a -s '-screen 0 1280x900x24'"
fi
(
	export HOME="$out/home" XDG_STATE_HOME="$out/home/state" XDG_CONFIG_HOME="$out/home/config"
	cd "$out"
	eval "$wrap \"\$app\" --script do.script docs/book.pdf"
) >"$out/log" 2>&1 || fail "the session to record failed"
record=$(ls "$out"/home/state/pagemoth/replay-*.script) || fail "nothing was recorded"
grep -q ' open .*book.pdf' "$record" || fail "the document is not in the recording"
grep -q ' text scheduler' "$record" || fail "typing is not in the recording"
grep -q ' text xxxxxxxxxxxxxx$' "$record" || fail "the key's field is not in the recording"
grep -q 'hush' "$record" && fail "what was typed as a key was written down"
[ "$(grep -c ' kd 11 ' "$record")" -eq 0 ] || fail "a letter typed as a key was written down"

# --- and playing it brings the same about, on a copy of the document
printf 'wait\nexpect tabs 1\nexpect page 12\nexpect mode normal\nquit\n' >"$out/checks.script"
REPLAY_CHECKS=$out/checks.script "$root/scripts/replay.sh" "$record" "$app" >"$out/log" 2>&1 || fail "the replay failed"
grep -q 'left out' "$out/log" && fail "part of a genuine recording was left out"

# --- a recording may end with a key held, as after a crash, and hold notes
grep ' open ' "$record" >"$out/held.script"
printf '# missing: a note\nat 1.000 kd 13 106 0 0\nat 1.500 kd 13 106 0 1\n' >>"$out/held.script"
"$root/scripts/replay.sh" "$out/held.script" "$app" >"$out/log" 2>&1 || fail "a replay with a key still held failed"
grep -q 'played to the end' "$out/log" || fail "a replay with a key still held did not end"

# --- started with nothing, the finder's choice is recorded too, and a replay
# opens nothing the recording does not say: not what is typed there again
rm "$record"
echo "restore = no" >>"$out/home/config/pagemoth/config" # started with nothing
printf 'wait\ntext %s\nwait\nkey Return\nwait\nexpect tabs 1\nquit\n' "$out/docs/notes.pdf" >"$out/pick.script"
(
	export HOME="$out/home" XDG_STATE_HOME="$out/home/state" XDG_CONFIG_HOME="$out/home/config"
	cd "$out"
	eval "$wrap \"\$app\" --script pick.script"
) >"$out/log" 2>&1 || fail "picking in the finder failed"
record=$(ls "$out"/home/state/pagemoth/replay-*.script)
grep -q ' open .*notes.pdf' "$record" || fail "what the finder opened is not in the recording"
grep -v ' open ' "$record" >"$out/again.script"
printf 'wait\nexpect tabs 0\nquit\n' >"$out/checks.script"
REPLAY_CHECKS=$out/checks.script "$root/scripts/replay.sh" "$out/again.script" "$app" >"$out/log" 2>&1 || fail "a replay opened a file of the reader's own"

# --- a recording from someone else cannot do what a test script can, nor get at
# the reader's own file by writing its line differently
cp "$out/docs/notes.pdf" "$out/mine.pdf"
cp "$out/mine.pdf" "$out/mine.before"
for hostile in "drop $out/mine.pdf
spoil" "shot $out/stolen.bmp" "record $out/mine.pdf" " at 0.100 open $out/mine.pdf
at 0.500 kd 11 104 0 0" "at 0.100  open $out/mine.pdf"; do
	printf '%s\n' "$hostile" >"$out/hostile.script"
	"$root/scripts/replay.sh" "$out/hostile.script" "$app" >"$out/log" 2>&1 || true
	cmp -s "$out/mine.pdf" "$out/mine.before" || fail "a recording changed a file of the reader's: $hostile"
	[ ! -e "$out/stolen.bmp" ] || fail "a recording wrote a file"
done
printf 'spoil\n' >"$out/hostile.script"
(cd "$out" && eval "$wrap \"\$app\" --replay hostile.script") >"$out/log" 2>&1 && fail "--replay ran a test command"

# --- started with last time's tabs, the mark that guards against a crash loop
# stays until the page in front has been drawn: drawing it may be what crashes
if [ "$(uname -s)" = Linux ]; then
	"$python" -I - "$out/heavy.pdf" <<'PY'
import sys, zlib
# one page of very many long strokes: seconds of drawing
ink = zlib.compress(b"".join(b"%d 0 m %d 792 l S\n" % (i % 612, 611 - i % 612) for i in range(400000)))
objs = [b"<< /Type /Catalog /Pages 2 0 R >>", b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R >>",
        b"<< /Length %d /Filter /FlateDecode >>\nstream\n" % len(ink) + ink + b"\nendstream"]
out, at = bytearray(b"%PDF-1.4\n"), []
for n, o in enumerate(objs):
    at.append(len(out))
    out += b"%d 0 obj\n" % (n + 1) + o + b"\nendobj\n"
x = len(out)
out += b"xref\n0 5\n0000000000 65535 f \n" + b"".join(b"%010d 00000 n \n" % a for a in at)
out += b"trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % x
open(sys.argv[1], "wb").write(out)
PY
	rm -rf "$out/heavy"
	mkdir -p "$out/heavy/state/pagemoth" "$out/heavy/config"
	printf '#front 0\n#open %s\n' "$out/heavy.pdf" >"$out/heavy/state/pagemoth/history"
	(
		export HOME="$out/heavy" XDG_STATE_HOME="$out/heavy/state" XDG_CONFIG_HOME="$out/heavy/config"
		cd "$out"
		eval "$wrap sh -c '\"\$0\" --foreground >/dev/null 2>&1 & p=\$!; sleep 2; [ -e heavy/state/pagemoth/history.restoring ]; r=\$?; kill -9 \$p; exit \$r' \"\$app\""
	) >"$out/log" 2>&1 || fail "the mark of restoring was lifted before the page was drawn"
fi

# --- a folder of documents: the unreadable one is named, the rest pass
mkdir "$out/folder"
cp "$out/docs/book.pdf" "$out/docs/greedy.pdf" "$out/docs/broken.pdf" "$out/folder/"
CORPUS_TIMEOUT=60 "$root/scripts/corpus.sh" "$out/folder" "$app" >"$out/log" 2>&1 || fail "corpus.sh reported a crash or stall"
grep -q '^failed: .*broken.pdf' "$out/log" || fail "the broken document was not named"
grep -q '3 documents, 0 crashed or stalled, 1 did not open' "$out/log" || fail "the count is wrong"
echo "ok   tools"
