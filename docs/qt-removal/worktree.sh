#!/bin/sh
# Creates the worktree ../netradiant-mu-PACKAGE with branch mu/PACKAGE from the current commit, with editor data installed.
set -eu
cd "$(dirname "$0")/../.."
directory="$(cd .. && pwd)/netradiant-mu-$1"
git worktree add -q -b "mu/$1" "$directory"
mkdir -p "$directory/install"
cp -R setup/data/tools/. "$directory/install/"
cp -R install/gamepacks "$directory/install/"
for part in MAJOR MINOR; do cp "install/RADIANT_$part" "$directory/install/"; done
echo "$directory"
