#!/bin/sh
# A run with two systems, 50 and 60 Hz, that declares no frequency: each
# command measures with that of its place, and says where it took it from.
#   frequency.sh COMTRADER TEST_FREQUENCY
set -e
ct=$1; writer=$2
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
fail() { echo "FAIL  $1"; shift; echo "$*" | head -c 900; echo; exit 1; }
"$writer" two.store || fail "the store's writer"
"$ct" init >/dev/null
"$ct" open two.store --as two >/dev/null

out=$("$ct" phasor two.N.a.v two.LS.b.i --at 0.15)
echo "$out" | grep -q 'N.a.v: 70711 V .*(f=50, measured on it)' || fail "a phasor at 50 Hz" "$out"
echo "$out" | grep -q 'LS.b.i: 70.7.*(f=60, measured on it)' || fail "and one at 60, in one command" "$out"
out=$("$ct" sequence --abc two.S.a.v,two.S.b.v,two.S.c.v --at 0.15)
echo "$out" | grep -q 'at 60 Hz (measured on S.a.v)' && echo "$out" | grep -q 'positive: 70711 V' || fail "sequence" "$out"
out=$("$ct" power --v two.N.a.v,two.N.b.v,two.N.c.v --i two.LN.a.i,two.LN.b.i,two.LN.c.i --at 0.15 --json)
echo "$out" | grep -q '"frequency_measured_on":"N.a.v"' || fail "power" "$out"
echo "ok    phasor, sequence and power: each at its own place's frequency"

out=$("$ct" analyze two --v S.a.v,S.b.v,S.c.v --i LS.a.i,LS.b.i,LS.c.i --json)
echo "$out" | grep -q '"frequency":60,"frequency_measured_on":"S.a.v"' && echo "$out" | grep -q '"type":"AG"' || fail "analyze on the side of 60 Hz" "$out"
out=$("$ct" analyze two --v N.a.v,N.b.v,N.c.v --i LS.a.i,LS.b.i,LS.c.i 2>&1) && fail "channels of two places" "$out"
echo "$out" | grep -q 'N.a.v is at 50 Hz and LS.a.i at 60 Hz: they are not of one place' || fail "that they are not, said" "$out"
echo "ok    analyze: 60 Hz on its side; voltages of one side with currents of the other are refused"

out=$("$ct" phasor two.dc.v --at 0.15 2>&1) && fail "a phasor of a direct voltage" "$out"
echo "$out" | grep -q 'dc.v does not show its frequency, and N.a.v is at 50 Hz and S.a.v at 60 Hz: give --freq' || fail "no guess between two" "$out"
"$ct" phasor two.dc.v --at 0.15 --freq 50 >/dev/null || fail "--freq decides"
out=$("$ct" phasor two.N.a.v --at 0.15 --freq 60); echo "$out" | grep -q '(f=60)' || fail "--freq is above the measure" "$out"
out=$("$ct" export two --comtrade x 2>&1) && fail "a COMTRADE has room for one frequency" "$out"
echo "$out" | grep -q 'give --freq 50 or 60' || fail "which is asked" "$out"
echo "ok    where it is not one, it is asked and not guessed; --freq is above all"

out=$("$ct" intervals two.trip --above 0.5)
echo "$out" | grep -q 'flows *224.9 ms  to *300.0 ms  for *75.1 ms' || fail "a state: from edge to edge" "$out"
echo "ok    intervals of a state needs no frequency"
echo "all passed"
