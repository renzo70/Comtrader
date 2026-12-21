#!/bin/sh
# `report` on a file, outside any project: the page, what analyze concludes,
# nothing left behind but the page; in a project: the page, its spec beside
# it, and nothing saved (no finding); on a record that gives no ratios (a
# .pl4), the loop's ohms are named as recorded, neither primary nor secondary,
# and voltages given in V are drawn in kV when they reach it.
#   report.sh COMTRADER sel421_ag_fault.cfg psrc074.pl4
set -e
ct=$1; rec=$2; pl4=$3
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
"$ct" open "$pl4" --as s >/dev/null
"$ct" report s --v V_L3RVTA,V_L3RVTB,V_L3RVTC --i I_L3RCTA_GND,I_L3RCTB_GND,I_L3RCTC_GND --freq 60 -o s.png >/dev/null
grep -q '"k":"loop ag","value":"13.15 Ω at 68.0° (R 4.924, X 12.2), as recorded"' s.json || fail "no ratios, no side" "$(grep -o '"k":"loop[^}]*' s.json)"
# its primaries are in V: the page gives kV
"$ct" report s --v V_BUS1A,V_BUS1B,V_BUS1C --i I_BUS1A_L1F1A,I_BUS1B_L1F1B,I_BUS1C_L1F1C --freq 60 -o b.png >/dev/null
grep -q '"ylabel":"U/kV"' b.json && grep -q '"k":"lowest","value":"V_BUS1A 84.32 kV RMS, 0.63 of before"' b.json ||
    fail "V to kV" "$(grep -o '"k":"lowest[^}]*' b.json)"
echo "ok    report on a file, in a project, and on a record with no ratios"
