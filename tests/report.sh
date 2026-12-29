#!/bin/sh
# `report` on a file, outside any project: the page, what analyze concludes,
# nothing left behind but the page; in a project: the page, its spec beside
# it, and nothing saved (no finding); on a record that gives no ratios (a
# .pl4), the loop's ohms are named as recorded, neither primary nor secondary,
# and voltages given in V are drawn in kV when they reach it. Its spec,
# drawn by plot: the page again (the window in it); with the legend where
# "legend_at" puts it, and with or without the boxes ("frame"); report
# gives both, --frame and --legend.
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
# the spec holds the window report picked: plot draws the page again, byte for byte
grep -q '"limits":\[' page.json || fail "the window in the spec" "$(cat page.json)"
cmp -s page.png again.png || fail "plot --spec: not the page report drew"
# where the legend goes: "legend_at" top (as with none given), right, none; nothing else
sed 's/^{/{"legend_at":"top",/' page.json > top.json && "$ct" plot --spec top.json -o top.png >/dev/null && cmp -s again.png top.png ||
    fail "legend_at top: the page as without it"
for at in right none; do
    sed "s/^{/{\"legend_at\":\"$at\",/" page.json > $at.json && "$ct" plot --spec $at.json -o $at.png >/dev/null && [ -s $at.png ] &&
        ! cmp -s again.png $at.png || fail "legend_at $at: drawn, and not as top"
done
cmp -s right.png none.png && fail "legend_at: right as none"
sed 's/^{/{"legend_at":"left",/' page.json > left.json
said=$("$ct" plot --spec left.json -o left.png 2>&1) && fail "legend_at left taken"
echo "$said" | grep -q 'legend_at: "left": top, right or none' || fail "legend_at left: what it says" "$said"
# without the boxes: "frame" box (as with none given) or axes; nothing else
sed 's/^{/{"frame":"box",/' page.json > box.json && "$ct" plot --spec box.json -o box.png >/dev/null && cmp -s again.png box.png ||
    fail "frame box: the page as without it"
sed 's/^{/{"frame":"axes",/' page.json > axes.json && "$ct" plot --spec axes.json -o axes.png >/dev/null && [ -s axes.png ] &&
    ! cmp -s again.png axes.png || fail "frame axes: drawn, and not as box"
sed 's/^{/{"frame":"axes","legend_at":"right",/' page.json > beside.json && "$ct" plot --spec beside.json -o beside.png >/dev/null &&
    [ -s beside.png ] && ! cmp -s axes.png beside.png || fail "frame axes, legend right: drawn, and not as with the legend at the top"
sed 's/^{/{"frame":"open",/' page.json > open.json
said=$("$ct" plot --spec open.json -o open.png 2>&1) && fail "frame open taken"
echo "$said" | grep -q 'frame: "open": box or axes' || fail "frame open: what it says" "$said"
# the same from report: --frame axes --legend right, into the spec it writes
"$ct" report r --digitals TRIP,52AA1 -o look.png --frame axes --legend right >/dev/null || fail "report --frame axes --legend right"
grep -q '"frame":"axes"' look.json && grep -q '"legend_at":"right"' look.json || fail "report: the look in its spec" "$(cat look.json)"
cmp -s look.png beside.png || fail "report --frame axes --legend right: as plot draws those keys"
! cmp -s look.png page.png || fail "report --frame axes --legend right: as without them"
"$ct" report r --digitals TRIP,52AA1 -o plain.png --frame box --legend top >/dev/null && cmp -s plain.png page.png &&
    ! grep -q '"frame"\|"legend_at"' plain.json || fail "report --frame box --legend top: as without them"
said=$("$ct" report r -o x.png --frame open 2>&1) && fail "report --frame open taken"
echo "$said" | grep -q -- '--frame open: box or axes' || fail "report --frame open: what it says" "$said"
said=$("$ct" report r -o x.png --legend left 2>&1) && fail "report --legend left taken"
echo "$said" | grep -q -- '--legend left: top, right or none' || fail "report --legend left: what it says" "$said"
[ ! -s .comtrader/findings.jsonl ] || fail "report saves nothing" "$(cat .comtrader/findings.jsonl)"
"$ct" open "$pl4" --as s >/dev/null
"$ct" report s --v V_L3RVTA,V_L3RVTB,V_L3RVTC --i I_L3RCTA_GND,I_L3RCTB_GND,I_L3RCTC_GND --freq 60 -o s.png >/dev/null
grep -q '"k":"loop ag","value":"12.45 Ω at 69.6° (R 4.33, X 11.67), as recorded"' s.json || fail "no ratios, no side" "$(grep -o '"k":"loop[^}]*' s.json)"
# its primaries are in V: the page gives kV
"$ct" report s --v V_BUS1A,V_BUS1B,V_BUS1C --i I_BUS1A_L1F1A,I_BUS1B_L1F1B,I_BUS1C_L1F1C --freq 60 -o b.png >/dev/null
grep -q '"ylabel":"U/kV"' b.json && grep -q '"k":"lowest","value":"V_BUS1A 84.32 kV RMS, 0.63 of before"' b.json ||
    fail "V to kV" "$(grep -o '"k":"lowest[^}]*' b.json)"
echo "ok    report on a file, in a project, and on a record with no ratios"
