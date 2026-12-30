#!/bin/sh
# A calculation the program was built with (calcs/unbalance.cpp, through
# Comtrader/calc/Calc.hpp): listed, well formed, run by `calc NAME` and by
# its name alone, at an instant and kept as a signal; against `sequence`,
# which measures the same another way.
#   calc.sh COMTRADER EXAMPLES
set -e
ct=$1; examples=$2
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
fail() { echo "FAIL  $1"; shift; echo "$*" | head -c 900; echo; exit 1; }
"$ct" init >/dev/null
"$ct" open "$examples"/1-comtrade/*.cfg --as r >/dev/null
"$ct" select r -a VAY,VBY,VCY,IAW,IBW,ICW >/dev/null

out=$("$ct" calc --list)
echo "$out" | grep -q '^unbalance a,b,c -> ratio (%)$' || fail "calc --list" "$out"
out=$("$ct" calc --list --json)
echo "$out" | grep -q '"inputs":\["a","b","c"\],"name":"unbalance","outputs":\[{"name":"ratio","unit":"%"}\]' || fail "calc --list --json" "$out"
out=$("$ct" calc --check) || fail "calc --check" "$out"
echo "$out" | grep -q '^calculations built in:.* unbalance' || fail "calc --check names them" "$out"
echo "ok    the calculations built in are listed, and well formed"

# in the fault, and before it: the name alone is the command
out=$("$ct" unbalance r.VAY,VBY,VCY --at 0.15)
echo "$out" | grep -q '^unbalance r.VAY,VBY,VCY at 0.15 s (f=50)$' && echo "$out" | grep -q '^  ratio: 13\.9[0-9]* %$' || fail "its name is a command" "$out"
same=$("$ct" calc unbalance r.VAY r.VBY r.VCY --at 0.15)
[ "$out" = "$same" ] || fail "calc NAME gives the same" "$same"
seq=$("$ct" sequence --abc r.VAY,VBY,VCY --at 0.15 | sed -n 's/.*unbalance (negative\/positive): \([0-9.]*\) %.*/\1/p')
mine=$(echo "$out" | sed -n 's/^  ratio: \([0-9.]*\) %$/\1/p')
awk -v a="$mine" -v b="$seq" 'BEGIN { exit !(a > 0 && b > 0 && (a - b) / b < 0.01 && (b - a) / b < 0.01) }' || fail "sequence measures the same within 1 %" "calc $mine, sequence $seq"
out=$("$ct" unbalance r.VAY,VBY,VCY --at 0.05 --json)
echo "$out" | grep -q '"calc":"unbalance"' && echo "$out" | grep -q '"outputs":{"ratio":{"unit":"%","value":0\.0[0-9]*}}' && echo "$out" | grep -q '"t":0.05' || fail "before the fault, as JSON" "$out"
out=$("$ct" unbalance r.VAY,VAY,VCY --at 0.05)
echo "$out" | grep -q '^  ratio: 100 %$' || fail "a phase given twice: 100 %" "$out"
echo "ok    unbalance: $mine % in the fault (sequence: $seq %), none to speak of before it"

# kept as a signal of the record, which the other commands then read
out=$("$ct" unbalance r.IAW,IBW,ICW --series --as UNB)
echo "$out" | grep -q '^calc unbalance r: 1000 points -> UNB$' || fail "--series" "$out"
out=$("$ct" stats r.UNB --json)
echo "$out" | grep -q '"max":' || fail "the signal kept is read by stats" "$out"
"$ct" status | grep -q 'derived=1$' || fail "it is selected" "$("$ct" status)"
grep -q 'calc unbalance r.IAW,IBW,ICW --series' .comtrader/history || fail "and in the history" "$(cat .comtrader/history)"
echo "ok    --series keeps its output as a signal of the record"

# what it refuses
out=$("$ct" unbalance r.VAY,VBY --at 0.15 2>&1) && fail "two channels for three" "$out"
echo "$out" | grep -q 'unbalance takes 3 channels (a,b,c), and 2 were given' || fail "said" "$out"
out=$("$ct" calc nosuch r.VAY 2>&1) && fail "a calculation there is not" "$out"
echo "$out" | grep -q "no calculation 'nosuch' was built into this comtrader (it has:.*unbalance" || fail "said, with those there are" "$out"
out=$("$ct" unbalance r.VAY,VBY,VCY --at 9 2>&1) && fail "an instant outside the record" "$out"
echo "$out" | grep -q 'is outside the record' || fail "said" "$out"
out=$("$ct" unbalance r.VAY,VBY,VCY --at 0.1 --series 2>&1) && fail "--at with --series" "$out"
echo "ok    the wrong number of channels, a name there is not, an instant outside: refused, and said"
