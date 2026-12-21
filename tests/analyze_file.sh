#!/bin/sh
# `analyze` on the records of the examples, as their files and in a project:
# the fault's type, its onset, its clearing and the trip; the two real faults
# between a and b under load; an ATP run, which needs its frequency said.
#   analyze_file.sh COMTRADER EXAMPLES_DIR
set -e
ct=$1; ex=$2
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
fail() { echo "FAIL $1"; shift; echo "$*" | head -c 600; echo; exit 1; }

# a to ground, on the file: nothing left behind
out=$("$ct" analyze "$ex/1-comtrade/sel421_ag_fault.cfg" --json)
echo "$out" | grep -q '"type":"AG"' || fail "type AG" "$out"
echo "$out" | grep -q '"onset":{"by":"delta","channel":"IAW","t":0.0925' || fail "onset" "$out"
echo "$out" | grep -q '"trip":{"after_onset_ms":9.4[0-9]*,"channel":"TRIP","t":0.102' || fail "trip" "$out"
echo "$out" | grep -q '"by":"zero","cleared":true' || fail "clearing" "$out"
echo "$out" | grep -q '"IBW":{"t":0.188}' || fail "pole b opens (its offset taken off)" "$out"
echo "$out" | grep -q '"loop":{"name":"ag"' || fail "loop" "$out"
[ "$(ls -A | wc -l)" -eq 0 ] || { echo "FAIL left behind:"; ls -A; exit 1; }
"$ct" analyze "$ex/1-comtrade/sel421_ag_fault.cfg" | grep -q 'fault     AG (phase a to ground)' || fail "text" ""

# the two faults between a and b, the load answering: one call, two records
out=$("$ct" analyze "$ex/2-two-records/sel421_ab_1705.cfg" "$ex/2-two-records/sel421_ab_1752.cfg" --json)
[ "$(echo "$out" | grep -o '"type":"AB"' | wc -l)" -eq 2 ] || fail "two AB" "$out"
[ "$(echo "$out" | grep -o '"ground":false' | wc -l)" -eq 2 ] || fail "no ground" "$out"
[ "$(echo "$out" | grep -o '"loop":{"name":"ab"' | wc -l)" -eq 2 ] || fail "loop ab" "$out"

# an ATP run does not say its frequency: its voltages show it; the voltages of
# the currents' own bus are taken
out=$("$ct" analyze "$ex/3-pl4/psrc074.pl4" --json)
echo "$out" | grep -q '"frequency":60,"frequency_measured_on":"V_BUS1A"' || fail "pl4 frequency" "$out"
out=$("$ct" analyze "$ex/3-pl4/psrc074.pl4" --freq 60 --json)
echo "$out" | grep -q '"type":"AG"' || fail "pl4 type" "$out"
echo "$out" | grep -q '"v":\["V_BUS1A","V_BUS1B","V_BUS1C"\]' || fail "pl4 voltages of BUS1" "$out"
# the other ends of the line show the same fault, and are named
echo "$out" | grep -q '"also":\[{"by":"zero","cleared":true,"i":\["I_L1F3A_L3F1A"' || fail "pl4: also in the other ends" "$out"
echo "$out" | grep -q '"notes"' && fail "pl4: no note, these currents are interrupted here" "$out"

# in a project: the line's k0 for the ground loop, the finding saved
"$ct" init >/dev/null
"$ct" open "$ex/1-comtrade/sel421_ag_fault.cfg" --as sel >/dev/null
out=$("$ct" analyze sel --z1 40,80 --z0 120,75 --save --json)
echo "$out" | grep -q '"k0":{"deg":-7.4[0-9]*,"mag":0.66' || fail "k0 from z1, z0" "$out"
echo "$out" | grep -q '"finding":"f1"' || fail "finding" "$out"
grep -q '"source":"comtrader analyze"' findings.jsonl || fail "findings.jsonl" "$(cat findings.jsonl)"
# a bay with two breakers: the line's current is the sum of its two CTs. Here
# the second input carries only its own level, so the fault reads the same.
out=$("$ct" analyze sel --i IAW+IAX,IBW+IBX,ICW+ICX --json)
echo "$out" | grep -q '"i":\["IAW+IAX","IBW+IBX","ICW+ICX"\]' || fail "sums named" "$out"
echo "$out" | grep -q '"type":"AG"' || fail "sums: type" "$out"
echo "$out" | grep -q '"IBW+IBX":{"t":0.188}' || fail "sums: pole b opens" "$out"
"$ct" phasor sel.IAW+sel.IAX --at 0.06 | grep -q '^sel.IAW+IAX: 437.0' || fail "sum, the record in each term" ""
if "$ct" analyze sel --i IAW+VAY,IBW,ICW >/dev/null 2>err.txt; then fail "A + kV should fail" ""; fi
grep -q 'A and kV do not add' err.txt || fail "A + kV message" "$(cat err.txt)"
# a line on the same towers: its residual in the ground loop, k0m times it.
# With this line's own residual standing for the other's, k0 0.3 and k0m 0.4
# are k0 0.7: the same loop, in analyze and in impedance.
# (to 12 figures: the two add the same currents in another order)
zof() { echo "$1" | grep -o '"z":{[^}]*}' | grep -o '[0-9.-]*[0-9]' | awk '{ printf "%.12g ", $1 }'; }
a=$("$ct" analyze sel --k0 0.3,0 --parallel IAW,IBW,ICW --k0m 0.4,0 --json)
b=$("$ct" analyze sel --k0 0.7,0 --json)
echo "$a" | grep -q '"k0m":{"deg":0,"mag":0.4},"name":"ag","parallel":"IAW+IBW+ICW"' || fail "k0m in the loop" "$a"
[ -n "$(zof "$a")" ] && [ "$(zof "$a")" = "$(zof "$b")" ] || fail "k0 + k0m with the own residual = k0" "$(zof "$a") $(zof "$b")"
"$ct" select sel -a all >/dev/null
a=$("$ct" impedance --loop ag --v sel.VAY,VBY,VCY --i sel.IAW,IBW,ICW --at 0.15 --k0 0.3,0 --parallel sel.IAW,IBW,ICW --k0m 0.4,0 2>/dev/null)
b=$("$ct" impedance --loop ag --v sel.VAY,VBY,VCY --i sel.IAW,IBW,ICW --at 0.15 --k0 0.7,0 2>/dev/null)
[ -n "$a" ] && [ "$a" = "$b" ] || fail "impedance: k0 + k0m with the own residual = k0" "$a / $b"
if "$ct" analyze sel --parallel IAW,IBW,ICW >/dev/null 2>err.txt; then fail "--parallel with no k0m should fail" ""; fi
grep -q 'go together' err.txt || fail "--parallel message" "$(cat err.txt)"

# currents that are not interrupted here while another set's are (the sound
# circuit of a double line): said. Here the voltages stand for such currents.
out=$("$ct" analyze sel --i VAY,VBY,VCY --json)
echo "$out" | grep -q '"notes":\["the currents analyzed are not interrupted here and those of IAW,IBW,ICW are' || fail "note" "$out"

# power in W, var and VA whatever the units' prefixes (kV, A)
"$ct" power --v sel.VAY,VBY,VCY --i sel.IAW,IBW,ICW --window 0.02,0.08 | grep -q '^S = 177.9 MVA' || fail "power: 177.9 MVA" ""
"$ct" power --v sel.VAY,VBY,VCY --i sel.IAW,IBW,ICW --window 0.02,0.08 --json | grep -q '"S":1778[0-9]*\.' || fail "power --json in VA" ""

if "$ct" analyze sel --trip NOPE >/dev/null 2>err.txt; then fail "--trip NOPE should fail" ""; fi
grep -q 'there are: .*TRIP' err.txt || fail "--trip says what there is" "$(cat err.txt)"
echo "ok    analyze on files and in a project"
