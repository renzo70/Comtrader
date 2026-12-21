#!/bin/sh
# `report` on a file, outside any project: the page, what analyze concludes,
# nothing left behind but the page; in a project: the page, its spec beside
# it, and nothing saved (no finding).
#   report.sh COMTRADER sel421_ag_fault.cfg
set -e
ct=$1; rec=$2
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
fail() { echo "FAIL $1"; [ -n "${2-}" ] && echo "$2" | head -c 400; exit 1; }
out=$("$ct" report "$rec" --json)
echo "$out" | grep -q '"type":"AG"' || fail "the fault: AG" "$out"
echo "$out" | grep -q '"file":"sel421_ag_fault.report.pdf"' || fail "the page's name" "$out"
[ -s sel421_ag_fault.report.pdf ] || fail "no sel421_ag_fault.report.pdf"
[ "$(ls -A | wc -l)" -eq 1 ] || { echo "FAIL left behind:"; ls -A; exit 1; }
rm sel421_ag_fault.report.pdf

mkdir p && cd p
"$ct" init >/dev/null
"$ct" open "$rec" --as r >/dev/null
said=$("$ct" report r --digitals TRIP,52AA1 -o page.png)
echo "$said" | grep -q '^wrote page.png: r: phase a to ground fault$' || fail "what report says" "$said"
[ -s page.png ] && [ -s page.json ] || fail "the page and its spec" "$(ls)"
grep -q '"k":"cleared","value":"84.7 ms: 94.0 ms after the onset, 4.7 cycles"' page.json || fail "the clearing, from the trigger" "$(cat page.json)"
grep -q '"ref":"r.52AA1"' page.json || fail "the digitals named" "$(cat page.json)"
"$ct" plot --spec page.json -o again.png >/dev/null || fail "plot draws the spec"
[ ! -s .comtrader/findings.jsonl ] || fail "report saves nothing" "$(cat .comtrader/findings.jsonl)"
echo "ok    report on a file and in a project"
