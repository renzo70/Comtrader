#!/bin/sh
# A run solved at two steps, kept as one record with two clocks (DESIGN 21;
# tests/store_writer.cpp writes it): the net's bus and line at 10 kHz, a
# converter's currents at 100 kHz, from one start. What reads it, what takes
# channels of two clocks and what refuses them, and the records refused.
#   clocks.sh COMTRADER STORE_WRITER [plot]
set -e
ct=$1; writer=$2; plot=${3-}
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
fail() { echo "FAIL  $1"; shift; echo "$*" | head -c 700; echo; exit 1; }
# refused, and saying why:  refused "what" 'words of the message' command...
refused() {
    what=$1; said=$2; shift 2
    out=$("$@" 2>&1) && fail "$what: should be refused" "$out"
    echo "$out" | grep -q "$said" || fail "$what: said" "$out"
}

"$writer" . || fail "the store's writer"
"$ct" init >/dev/null
out=$("$ct" open multi.store --as m) || fail "open a record of two clocks" "$out"
[ "$out" = "opened m: 10 analog, 1 digital, 2 clocks: net 2001 samples @ 10000 Hz, fast 20001 samples @ 100000 Hz" ] || fail "open: what it holds" "$out"
out=$("$ct" info m) || fail "info" "$out"
echo "$out" | grep -q '^clocks:            net: 10000 Hz, 2001 samples, 7 channels$' || fail "info: the net's clock" "$out"
echo "$out" | grep -q '^                   fast: 100000 Hz, 20001 samples, 3 channels$' || fail "info: the fast clock" "$out"
echo "$out" | grep -q 'their steps in a whole ratio, from one start$' || fail "info: the steps fall on one another" "$out"
echo "$out" | grep -q '^duration:          0.2$' || fail "info: what the two cover" "$out"
echo "$out" | grep -q '^sample_rate:' && fail "info: a record of two clocks has no rate of its own" "$out"
out=$("$ct" info m --json)
echo "$out" | grep -q '"clocks":\[{"channels":7,"name":"net","sample_rate":10000,"samples":2001,"start":0,"step":0.0001},{"channels":3,"name":"fast","sample_rate":100000,' || fail "info --json: the clocks" "$out"
echo "$out" | grep -q '"clocks_aligned":true' || fail "info --json: aligned" "$out"
echo "$out" | grep -q '"sample_rate":[0-9.]*,"samples":[0-9]*,"start_time\|"duration":0.2,"nominal' || fail "info --json: the duration" "$out"
out=$("$ct" channels m analog)
echo "$out" | grep -q '^A INV.a.i  \[fast\]$' && echo "$out" | grep -q '^A P.b.v  \[net\]$' || fail "channels: each with its clock" "$out"
"$ct" channels m analog --json | grep -q '"clock":{"INV.a.i":"fast",.*"P.a.v":"net"' || fail "channels --json: the clock of each" "$("$ct" channels m analog --json)"
echo "ok    open, info and channels tell the two clocks: net at 10 kHz (7 channels), fast at 100 kHz (3)"

# each signal is read on its own clock
"$ct" select m -a all >/dev/null
out=$("$ct" phasor m.INV.a.i m.P.a.v --at 0.08)
echo "$out" | grep -q '^m.INV.a.i: 141.42 A @ -28.65 deg (f=50)$' || fail "a phasor on the fast clock" "$out"
echo "$out" | grep -q '^m.P.a.v: 132790 V @ 0.00 deg (f=50)$' || fail "a phasor on the net's clock" "$out"
out=$("$ct" sequence --abc m.INV.i --at 0.08)
echo "$out" | grep -q 'positive: 141.42 A @ -28.65 deg' || fail "the sequences of the fast clock's currents" "$out"
out=$("$ct" analyze m --json) || fail "analyze" "$out"
echo "$out" | grep -q '"type":"BG"' && echo "$out" | grep -q '"channels":{"i":\["L1.a.i","L1.b.i","L1.c.i"\],.*"v":\["P.a.v","P.b.v","P.c.v"\]}' || fail "analyze: the net's fault, from the net's sets" "$out"
echo "ok    each signal on its clock: 141.42 A at -28.65 deg at 100 kHz, 132790 V at 10 kHz; analyze finds BG in the net"

# what measures each channel at an instant takes them of two clocks
out=$("$ct" power --v m.P.v --i m.INV.i --at 0.08) || fail "power, the voltages of one clock and the currents of the other" "$out"
echo "$out" | grep -q '^S = 56.34 MVA$' && echo "$out" | grep -q '^pf = 0.8776$' || fail "power: 3 x 132.79 kV x 141.42 A, at 28.65 deg" "$out"
out=$("$ct" table m.P.b.v,INV.a.i --dt 0.05 --bare) || fail "table of two clocks" "$out"
echo "ok    at an instant, across clocks: power of the net's voltages and the converter's currents, 56.34 MVA"

# what takes its channels sample for sample refuses two clocks, and says them
both='P.a.v (clock net, 10000 Hz) and INV.[ab].i (clock fast, 100000 Hz) are not sampled alike'
refused "a calculation" 'INV.b.i and P.a.v are not sampled alike' "$ct" unbalance m.P.a.v,INV.b.i,INV.c.i --at 0.1
refused "an impedance" "$both: an impedance" "$ct" impedance --loop bg --v m.P.v --i m.INV.i --k0 0.7,5 --at 0.12
refused "a series of sequences" "$both: the sequences' series" "$ct" phasor --series --abc m.P.a.v,INV.b.i,INV.c.i
refused "analyze" "$both: analyze" "$ct" analyze m --v P.v --i INV.i
out=$("$ct" impedance --loop bg --v m.P.v --i m.L1.i --k0 0.7,5 --at 0.12) || fail "an impedance on one clock" "$out"
echo "$out" | grep -q '^m Zbg: .* = 19.51 ohm @ 44.22 deg' || fail "the impedance of the net's loop" "$out"
echo "ok    sample for sample, two clocks are refused (calc, impedance, phasor --series --abc, analyze), and one is taken"

# what is kept from a clock's signals is on their time
out=$("$ct" phasor --series --abc m.INV.i --as INV) || fail "a series on the fast clock" "$out"
out=$("$ct" stats m.INV1m --json)
echo "$out" | grep -q '"max":141.4[0-9]*' || fail "the positive sequence kept: 141.42 A" "$out"
out=$("$ct" unbalance m.INV.i --series --as UNB) || fail "a calculation kept" "$out"
echo "$out" | grep -q '^calc unbalance m: 20001 points -> UNB$' || fail "a point for each sample of the fast clock" "$out"
cp .comtrader/signals/m/INV.a.i.f64 twice.f64
out=$("$ct" import m twice.f64 --as COPY --from INV.a.i --unit A) || fail "import a signal made from one of the fast clock" "$out"
out=$("$ct" phasor m.COPY --at 0.08)
echo "$out" | grep -q '^m.COPY: 141.42 A @ -28.65 deg' || fail "the imported signal is on the clock of what it was made from" "$out"
refused "import of what is of two clocks" 'the record has several clocks' "$ct" import m twice.f64 --as BOTH --from INV.a.i,P.a.v
echo "ok    what is made from a clock's signals stays on it: a series, a calculation, an imported signal"

# what does not write a record of two clocks yet says so
refused "export" 'm has 2 clocks (net, fast), and export takes a record of one' "$ct" export m --comtrade out/x
refused "export --csv" 'm has 2 clocks (net, fast)' "$ct" export m --csv out
[ ! -e out ] || fail "export refused should write nothing" "$(ls out)"

# records this program is not to read: refused when opened, and nothing kept
again() { rm -rf "$1.store"; cp -r multi.store "$1.store"; sed "$2" multi.store/meta.json > "$1.store/meta.json"; }
again newer 's/"version": 2/"version": 3/'
refused "a newer version" 'newer is written in version 3 of the record format, and this comtrader reads up to version 2' "$ct" open newer.store --as newer
[ ! -e .comtrader/signals/newer ] || fail "a record refused should not be kept"
again nostep 's/"step": 1e-05, //'
refused "a clock without its step" 'clock fast does not say its step' "$ct" open nostep.store --as nostep
again nowhere 's/"clock": "fast", "unit": "A", "kind": "branch_current", "stats": {"abs_max": 219.9/"clock": "other", "unit": "A", "kind": "branch_current", "stats": {"abs_max": 219.9/'
refused "a signal on a clock there is not" 'is on clock other, which the record does not have' "$ct" open nowhere.store --as nowhere
again unsaid 's/"clock": "net", "unit": "", //'
refused "a signal that says no clock" 'ctl.p does not say which of the record.s clocks it is on' "$ct" open unsaid.store --as unsaid
"$ct" status | grep -q 'records:   1  \[m\]' || fail "only the record that is read is in the project" "$("$ct" status)"
echo "ok    refused: a newer version of the format, a clock without step, a signal on no clock of the record"

# a record of one base is what it was: version 1 with its time, and version 2 with one clock
out=$("$ct" open run.store --as one) || fail "open a record of one base" "$out"
[ "$out" = "opened one: 7 analog, 1 digital, 2001 samples @ 10000 Hz" ] || fail "a record of one base, as before" "$out"
rm -rf single.store; cp -r run.store single.store
sed -e 's/"version": 1/"version": 2/' -e 's/^  "time": {\(.*\)},$/  "clocks": {"only": {\1}},/' run.store/meta.json > single.store/meta.json
grep -q '"clocks": {"only": {"type"' single.store/meta.json || fail "the test's record of one clock" "$(head -c 400 single.store/meta.json)"
out=$("$ct" open single.store --as single) || fail "open a record of one clock" "$out"
[ "$out" = "opened single: 7 analog, 1 digital, 2001 samples @ 10000 Hz" ] || fail "one clock: its rate is the record's" "$out"
"$ct" select single -a all >/dev/null
out=$("$ct" compare one single) || fail "compare the two" "$out"
echo "$out" | tail -1 | grep -q 'PASS' || fail "the same record, written both ways" "$out"
echo "ok    a record of one base reads as before, written with its time (version 1) or with one clock (version 2)"

[ "$plot" = plot ] || { echo "ok    (no plot in this build: look and plot not tried)"; exit 0; }
out=$("$ct" look m -o look.png) || fail "look" "$out"
echo "$out" | grep -q '10 analog on 4 axes' || fail "look: the channels of both clocks" "$out"
grep -q '"title": *"INV.i: currents, peak 220 A"' look.json || fail "look: the fast clock's currents have their axis" "$(head -c 500 look.json)"
out=$("$ct" plot m.P.a.v,INV.a.i -o both.png --json) || fail "plot of two clocks" "$out"
echo "$out" | grep -q '"traces":\[\["m.P.a.v","m.INV.a.i"\]\]' && [ -s both.png ] || fail "plot: the two traces" "$out"
echo "ok    look and plot draw the two clocks on one time"
