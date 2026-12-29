#!/bin/sh
# Stands in for curl in the UI tests (tests/ui/run.sh).
here=$(cd "$(dirname "$0")/.." && pwd)
echo "$@" >>"$here/curl-args"
config=$(cat)
printf '%s\n' "$config" >>"$here/curl-config"
case $config in
*/because?*) # out of reach the first time
	[ -e "$here/reached" ] || { : >"$here/reached"; printf '\n000'; exit 7; }
	printf '[{"hwi":{"hw":"because"},"fl":"conjunction","shortdef":["for the reason that"]}]\n200'
	;;
*testkey-refused*) printf 'Invalid API key. Not subscribed for this reference.\n200' ;;
*/scheduler?*)
	# once only: after that the answer must come from what was kept
	[ -e "$here/scheduled" ] && { printf '\n000'; exit 7; }
	: >"$here/scheduled"
	sleep 1
	printf '%s\n200' '[{"meta":{"id":"scheduler"},"hwi":{"hw":"sched*ul*er","prs":[{"mw":"\u02c8ske-j\u00fc-l\u0259r"}]},"fl":"noun","et":[["text","from {it}schedule{\/it} + {it}-er{\/it}"]],"shortdef":["one that schedules","a program that decides which task runs next"]}]'
	;;
*) printf '["schedule"]\n200' ;;
esac
