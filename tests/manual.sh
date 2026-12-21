#!/bin/sh
# The manual (doc/comtrader.1.in) and the program agree: every command the
# program lists is in the manual, and the manual names no command the
# program does not have; it is well formed (groff, when there is one); it is
# installed. And the help of one command: help CMD, CMD --help, CMD -h.
#     manual.sh COMTRADER BUILD/comtrader.1 CMAKE BUILD_DIR
set -u
ct=$1
man=$2
cmake=$3
build=$4
fail() { echo "FAIL  $1"; [ -n "${2-}" ] && echo "      $2"; rm -rf "$tmp"; exit 1; }
tmp=$(mktemp -d)
cd "$tmp" || exit 1

[ -f "$man" ] || fail "the manual is made" "$man"
grep -q '@COMTRADER' "$man" && fail "the manual: the version and the date written in" "$(grep '@COMTRADER' "$man")"
head -5 "$man" | grep -q "^\.TH COMTRADER 1 \"[0-9-]*\" \"Comtrader $("$ct" version --json | sed -n 's/.*"version":"\([^"]*\)".*/\1/p')\"" \
    || fail "the manual: the program's version" "$(grep '^\.TH' "$man")"

# the commands: the program's, and the manual's (.TP then .B NAME, in COMMANDS)
"$ct" help --json | tr '{' '\n' | sed -n 's/.*"name":"\([^"]*\)".*/\1/p' | sort > program.txt
awk '/^\.SH COMMANDS/{on=1; next} /^\.SH /{on=0} on && prev==".TP" && /^\.B [a-z]+$/ {print $2} {prev=$0}' "$man" | sort > manual.txt
[ -s program.txt ] || fail "the program lists its commands"
missing=$(comm -23 program.txt manual.txt | tr '\n' ' ')
[ -z "$missing" ] || fail "every command is in the manual" "not there: $missing"
extra=$(comm -13 program.txt manual.txt | tr '\n' ' ')
[ -z "$extra" ] || fail "the manual names only commands there are" "not in the program: $extra"

# well formed
if command -v groff >/dev/null 2>&1; then
    said=$(groff -man -ww -z "$man" 2>&1)
    [ -z "$said" ] || fail "groff reads it without a warning" "$said"
fi

# installed beside the command
"$cmake" --install "$build" --prefix "$tmp/prefix" >/dev/null || fail "cmake --install"
[ -f "$tmp/prefix/share/man/man1/comtrader.1" ] || fail "installed in share/man/man1" "$(find "$tmp/prefix" -type f)"

# help of one command, in a project or not
h=$("$ct" help analyze) || fail "help analyze"
echo "$h" | head -1 | grep -q '^comtrader analyze: A fault read from a record' || fail "help analyze: what it does" "$h"
echo "$h" | grep -q '^  comtrader analyze \[REC' || fail "help analyze: how it is written" "$h"
[ "$("$ct" analyze --help)" = "$h" ] || fail "analyze --help is help analyze"
[ "$("$ct" analyze -h)" = "$h" ] || fail "analyze -h is help analyze"
"$ct" help locate --json | grep -q '"name":"locate"' || fail "help locate --json"
"$ct" help nosuch >/dev/null 2>err.txt && fail "help of a command there is not: an error"
grep -q "no command 'nosuch'" err.txt || fail "help of a command there is not: said" "$(cat err.txt)"

cd /
rm -rf "$tmp"
echo "ok    the manual has every command, is well formed and installed; help of one command"
