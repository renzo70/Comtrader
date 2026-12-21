#!/bin/sh
# comtrader version: the number, the commit it was built from, the author
# and the license; help's last line; and cmake/Version.cmake on a source with
# no git (an archive GitHub made: .git_archival.txt filled in, or not).
#     version.sh COMTRADER CMAKE SOURCE_DIR
set -u
ct=$1
cmake=$2
src=$3
fail() { echo "FAIL  $1"; [ -n "${2-}" ] && echo "      $2"; rm -rf "$tmp"; exit 1; }
tmp=$(mktemp -d)

v=$("$ct" version) || fail "version runs"
first=$(echo "$v" | head -1)
echo "$first" | grep -Eq '^comtrader [0-9]+\.[0-9]+\.[0-9]+(-dev)?( \([0-9a-f]{7}(-dirty)?\))?$' || fail "version: its first line" "$first"
echo "$v" | grep -q '^Copyright (C) 20[0-9][0-9] Renzo Fabian <renzo.fe@ieee.org>$' || fail "version: the author, and how to write to him" "$v"
echo "$v" | grep -q '^License GPLv3' || fail "version: the license" "$v"
echo "$v" | grep -q 'NO WARRANTY' || fail "version: no warranty" "$v"
echo "$v" | grep -q '^https://github.com/renzo70/Comtrader$' || fail "version: the repository" "$v"
[ "$("$ct" --version)" = "$v" ] || fail "--version is version"
LC_ALL=C grep -q '[^ -~]' <<EOF2 && fail "version: ASCII only (a Windows console shows it as it is)" "$v"
$v
EOF2
"$ct" version --json | grep -q '"license":"GPL-3.0"' || fail "version --json" "$("$ct" version --json)"
"$ct" help | tail -1 | grep -q '^Comtrader .*, by Renzo Fabian: https://github.com/renzo70/Comtrader' || fail "help: its last line" "$("$ct" help | tail -1)"

# the commit, from a source with no git
mkdir "$tmp/filled" "$tmp/unfilled" "$tmp/none"
printf 'commit: 1a2b3c4d5e6f\n' > "$tmp/filled/.git_archival.txt"
printf 'commit: $Format:%%h$\n' > "$tmp/unfilled/.git_archival.txt"
for d in filled unfilled none; do
    "$cmake" -DSRC="$tmp/$d" -DOUT="$tmp/$d/v.cpp" -DVERSION=9.8.7-dev -P "$src/cmake/Version.cmake" || fail "Version.cmake runs ($d)"
done
grep -q 'kComtraderVersion\[\] = "9.8.7-dev";' "$tmp/none/v.cpp" || fail "Version.cmake: the number" "$(cat "$tmp/none/v.cpp")"
grep -q 'kComtraderCommit\[\] = "1a2b3c4";' "$tmp/filled/v.cpp" || fail "Version.cmake: the commit GitHub wrote in" "$(cat "$tmp/filled/v.cpp")"
grep -q 'kComtraderCommit\[\] = "";' "$tmp/unfilled/v.cpp" || fail "Version.cmake: no commit when the file was not filled in"
grep -q 'kComtraderCommit\[\] = "";' "$tmp/none/v.cpp" || fail "Version.cmake: no commit with no git and no file"
# written again only when it changes
touch -t 200001010000 "$tmp/none/v.cpp"
"$cmake" -DSRC="$tmp/none" -DOUT="$tmp/none/v.cpp" -DVERSION=9.8.7-dev -P "$src/cmake/Version.cmake"
[ -z "$(find "$tmp/none/v.cpp" -newer "$tmp/filled/v.cpp")" ] || fail "Version.cmake: the same version leaves the file as it was"

rm -rf "$tmp"
echo "ok    version: number, commit, author, license; help's last line; the commit of an archive"
