#!/bin/sh
# A run's store as CTP writes it (tests/store_writer.cpp): its channels named
# as the case names them (P.a.v, L1.b.i, ctl.p, BRK.b.closed), in groups (P.v,
# L1.i). A group stands for its members wherever a list of channels is taken;
# analyze and look know the phases by the groups, not by guessing from names.
#   ctp_store.sh COMTRADER STORE_WRITER [plot]
set -e
ct=$1; writer=$2; plot=${3-}
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
fail() { echo "FAIL  $1"; shift; echo "$*" | head -c 600; echo; exit 1; }

"$writer" . || fail "the store's writer"
"$ct" init >/dev/null
out=$("$ct" open run.store --as run) || fail "open the store" "$out"
echo "$out" | grep -q 'opened run: 7 analog, 1 digital, 2001 samples @ 10000 Hz' || fail "open: what it holds" "$out"

# a group, in a list of channels: its members
out=$("$ct" select run -a P.v,L1.i,ctl.p) || fail "select by groups" "$out"
echo "$out" | grep -q 'selected run: 7 analog$' || fail "select P.v,L1.i,ctl.p: seven channels" "$out"
out=$("$ct" select run -a P.v,L1.i,ctl.p --json) || fail "select by groups, --json" "$out"
for ch in P.a.v P.b.v P.c.v L1.a.i L1.b.i L1.c.i ctl.p; do
    echo "$out" | grep -q "\"$ch\":{" && echo "$out" | grep -q "\"file\":\"[^\"]*/signals/run/$ch.f64\"" \
        || fail "select: $ch, in its file" "$out"
done
"$ct" select run -a Q.v 2>/dev/null && fail "select of a name that is no channel nor group should fail"
out=$("$ct" stats run.L1.i --json) || fail "stats of a group" "$out"
echo "$out" | grep -q '"run.L1.a.i".*"run.L1.b.i".*"run.L1.c.i"' || fail "stats of L1.i: its three phases" "$out"
echo "$out" | grep -q '"run.L1.b.i":{"abs_max":2999.9' || fail "stats: the faulted phase's peak" "$out"
echo "ok    a group in a list is its members: P.v, L1.i (select, stats)"

# analyze: the voltages and the currents told by their groups
out=$("$ct" analyze run --json) || fail "analyze" "$out"
echo "$out" | grep -q '"channels":{"i":\["L1.a.i","L1.b.i","L1.c.i"\],"v":\["P.a.v","P.b.v","P.c.v"\]}' || fail "analyze: the sets are the groups" "$out"
echo "$out" | grep -q '"type":"BG"' || fail "analyze: phase b to ground" "$out"
out=$("$ct" analyze run --v P.v --i L1.i --json) || fail "analyze --v P.v --i L1.i" "$out"
echo "$out" | grep -q '"type":"BG"' || fail "analyze given the groups" "$out"
echo "ok    analyze knows the phases by the groups: BG, from L1.i and P.v"

# compare: a channel of the run and the same one of an ATP .pl4 (named by
# the .pl4's reader) are paired by the run's "pl4" names
"$ct" open twin.store --as atp >/dev/null || fail "open the twin"
out=$("$ct" compare run atp) || fail "compare the run with its twin" "$out"
for pair in 'P.a.v ~ V_PA' 'P.c.v ~ V_PC' 'L1.a.i ~ I_PA_QA' 'L1.b.i ~ I_PB_QB'; do
    echo "$out" | grep -q "^$pair: .* pass\$" || fail "compare: $pair" "$out"
done
[ "$(echo "$out" | grep -c ' ~ .*: scale=')" = 6 ] || fail "compare: the six channels the two have" "$out"
echo "$out" | tail -1 | grep -q 'PASS' || fail "compare: the verdict" "$out"
out=$("$ct" compare atp run --ch I_PB_QB --json) || fail "compare the other way, one channel" "$out"
echo "$out" | grep -q '"I_PB_QB":{.*"as":"L1.b.i"' || fail "compare the other way: I_PB_QB is L1.b.i" "$out"
echo "ok    compare pairs the run's channels with an ATP .pl4's by their pl4 names (P.a.v ~ V_PA, L1.b.i ~ I_PB_QB)"

[ "$plot" = plot ] || { echo "ok    (no plot in this build: look and plot not tried)"; exit 0; }

# plot --spec: a group's signal is a trace a phase, labelled and coloured by it
printf '{"axes": [{"type": "analog", "signals": [{"ref": "run.L1.i", "label": "I"}]},
                  {"type": "analog", "signals": [{"ref": "run.P.v"}, {"ref": "run.ctl.p"}]},
                  {"type": "digital", "signals": [{"ref": "run.BRK.b.closed"}]}]}' > fig.json
out=$("$ct" plot --spec fig.json -o fig.png --json) || fail "plot a spec with groups" "$out"
echo "$out" | grep -q '"traces":\[\["I A","I B","I C"\],\["A","B","C","run.ctl.p"\],\["run.BRK.b.closed"\]\]' || fail "plot: a trace a phase" "$out"
[ -s fig.png ] || fail "plot: the picture"
echo "ok    plot --spec: run.L1.i is I A, I B, I C; run.P.v is A, B, C"

# look: an axis a group, called by it
out=$("$ct" look run -o look.png) || fail "look" "$out"
grep -q '"title": *"L1.i: currents, peak 3 kA"' look.json || fail "look: the currents' axis is L1.i's" "$(cat look.json | head -c 600)"
grep -q '"title": *"P.v: voltages, peak 188 kV"' look.json || fail "look: the voltages' axis is P.v's" "$(cat look.json | head -c 600)"
echo "ok    look: an axis for each group (P.v, L1.i), its phases A, B, C"
