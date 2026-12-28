#!/bin/sh
# Budgets for what a reader notices: how long a tour of a long document takes,
# how much memory it needs, and that nothing runs while nothing happens. The
# budgets are loose, to catch a real regression and not a slow runner.
# Linux, after make BUNDLED=1; needs xvfb-run, python3 and GNU time.
set -eu
cd "$(dirname "$0")/.."
app=$PWD/build/pagemoth
dir=$PWD/build/bench
rm -rf "$dir"
mkdir -p "$dir/home"
python3 -I -B - "$PWD/tests/ui" "$dir" <<'PY'
import pathlib, sys
sys.path.insert(0, sys.argv[1])
import make_pdf
pathlib.Path(sys.argv[2], "long.pdf").write_bytes(make_pdf.build(2000))
PY
export HOME="$dir/home" XDG_STATE_HOME="$dir/home/state" XDG_CONFIG_HOME="$dir/home/config" XDG_CACHE_HOME="$dir/home/cache"
screen="-screen 0 1280x1024x24"

cat >"$dir/tour.script" <<'EOS'
wait
key /
text nosuchword
key Return
wait
key Escape
key S-G
wait
key g
key g
wait
key S-T
wait
key Escape
key -
key -
key -
wait
quit
EOS
/usr/bin/time -o "$dir/time" -f "%e %M" xvfb-run -a -s "$screen" "$app" --script "$dir/tour.script" "$dir/long.pdf" >"$dir/log" 2>&1 ||
	{ cat "$dir/log"; echo "bench: the tour failed" >&2; exit 1; }
read -r seconds peak <"$dir/time"

# Idle: the processor time used over five quiet seconds, after it has settled.
xvfb-run -a -s "$screen" sh -c '"$0" --foreground "$1" >/dev/null 2>&1 & p=$!
	sleep 6; a=$(cut -d" " -f14,15 /proc/$p/stat); sleep 5; b=$(cut -d" " -f14,15 /proc/$p/stat)
	kill $p || exit 1; echo "$a $b" >"$2"' "$app" "$dir/long.pdf" "$dir/ticks"
read -r u0 s0 u1 s1 <"$dir/ticks"
idle_ms=$(((u1 + s1 - u0 - s0) * 1000 / $(getconf CLK_TCK)))

report() {
	echo "| | measured | budget |"
	echo "| --- | --- | --- |"
	echo "| a tour of 2000 pages | $seconds s | ${MAX_SECONDS:=60} s |"
	echo "| peak memory | $((peak / 1024)) MB | ${MAX_MB:=800} MB |"
	echo "| processor time in 5 idle seconds | $idle_ms ms | ${MAX_IDLE_MS:=100} ms |"
}
report | tee "$dir/report.md"
[ -z "${GITHUB_STEP_SUMMARY:-}" ] || cat "$dir/report.md" >>"$GITHUB_STEP_SUMMARY"
[ "${seconds%.*}" -lt "${MAX_SECONDS:-60}" ] && [ $((peak / 1024)) -lt "${MAX_MB:-800}" ] && [ "$idle_ms" -le "${MAX_IDLE_MS:-100}" ] ||
	{ echo "bench: over budget" >&2; exit 1; }
