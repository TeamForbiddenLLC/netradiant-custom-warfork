#!/bin/sh
# Runs scripts/*.txt in the editor and collects the screenshots and maps they write.
# SCRIPTS is another directory of scripts. Without WARFORK_DATA there are no textures, and scripts
# with the line "# needs WARFORK_DATA" are skipped.
# RADIANT_ARGS are more arguments, for example settings: RADIANT_ARGS="-warfork.game-QE4StyleWindows 2" for the layout with 4 views.
# Usage: WARFORK_DATA=/path/to/basewf run.sh <directory of the radiant executable> <output directory> [script name...]
# RADIANT_SCRIPT_WINDOWS=1 simulates tool windows that are windows of the system, for the scripts in ../interface.
# If there is NAME.again beside NAME.txt, it runs after it with the same settings, like a restart of the editor. Its log is again.txt.
# A script that takes longer than TIME_LIMIT seconds (60) fails. Uses a temporary home, so your settings are neither read nor changed.
set -eu
editor=$(cd "$1" && pwd)
[ -x "$editor/radiant" ] || { echo "no editor in $editor" >&2; exit 1; }
mkdir -p "$2"; output=$(cd "$2" && pwd)
shift 2
here=$(cd "$(dirname "$0")" && pwd)
: "${SCRIPTS:=$here/scripts}"
SCRIPTS=$(cd "$SCRIPTS" && pwd)
[ $# -gt 0 ] || set -- $(cd "$SCRIPTS" && ls *.txt | sed 's/\.txt$//')
work=$(mktemp -d "${TMPDIR:-/tmp}/radiant-script.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/basewf/maps" "$work/engine/basewf/scripts"
for pk3 in "${WARFORK_DATA:-/nonexistent}"/*.pk3; do [ ! -e "$pk3" ] || ln -s "$pk3" "$work/engine/basewf/"; done
cp "$here/reference.map" "$work/engine/basewf/maps/"
echo common > "$work/engine/basewf/scripts/shaderlist.txt"
[ ! -d "$SCRIPTS/basewf" ] || cp -R "$SCRIPTS/basewf" "$work/engine/" # files the scripts need
run(){ # script, log. Uses $name
	( cd "$editor" && HOME="$work/$name" RADIANT_SCRIPT_OUTPUT="$output/$name" perl -e 'alarm shift; exec @ARGV or die' "${TIME_LIMIT:-60}" ./radiant \
		-global-gamefile warfork.game -warfork.game-EnginePath "$work/engine/" ${RADIANT_ARGS:-} \
		-script "$SCRIPTS/$1" "$work/engine/basewf/maps/reference.map" > "$output/$name/$2" 2>&1 )
}
count=0
for name; do
	if [ -z "${WARFORK_DATA:-}" ] && grep -q "^# needs WARFORK_DATA" "$SCRIPTS/$name.txt"; then touch "$work/$name.skipped"; continue; fi
	mkdir -p "$output/$name" "$work/$name"
	rm -f "$output/$name/again.txt"
	( run "$name.txt" log.txt && { [ ! -e "$SCRIPTS/$name.again" ] || run "$name.again" again.txt; } && touch "$work/$name.ok" ) &
	count=$((count + 1))
	[ $((count % ${JOBS:-6})) -ne 0 ] || wait # some scripts measure motion, which needs an idle processor
done
wait
status=0
for name; do
	if [ -e "$work/$name.ok" ]; then echo "ok $name"; elif [ -e "$work/$name.skipped" ]; then echo "skipped $name, needs WARFORK_DATA"; else echo "FAILED $name, see $output/$name/log.txt"; cat "$output/$name"/log.txt "$output/$name"/again.txt 2>/dev/null | grep "script: failed" | sort -u; status=1; fi
done
exit $status
