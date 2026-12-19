#!/bin/sh
# comtrader capture: a stretch of a live run, taken on a trigger, kept as a
# record of the project (DESIGN §14.4). The ring is the test writer's
# (ring_writer.cpp): a 50 Hz system at 10 kHz, phase a to ground from
# FAULT_AT for five cycles, then the three currents stop.
#     capture.sh COMTRADER RING_WRITER
set -u
ct=$1
writer=$2
tmp=$(mktemp -d)
ring=/dev/shm/openhil.ct-cap-$$
name=ct-cap-$$
wpid=
fail() { echo "FAIL  $1"; [ -n "${2-}" ] && echo "      $2"; [ -n "$wpid" ] && kill "$wpid" 2>/dev/null; rm -rf "$tmp" "$ring"; exit 1; }
[ -d /dev/shm ] || { echo "ok    (no /dev/shm here: not run)"; exit 0; }
cd "$tmp" || exit 1

# ---- waiting for the run: the capture starts first, the fault comes 0.8 s into the run
( sleep 0.3; exec "$writer" "$ring" 10000 1.5 0.8 50 ) &
wpid=$!
"$ct" capture --live "$name" --on L1.a.i --above 2000 --timeout 10 --json > one.json 2> err.txt || fail "a capture on a level" "$(cat one.json err.txt)"
wait "$wpid"; wpid=
grep -q '"ok":true' one.json || fail "a capture answers ok" "$(cat one.json)"
rec=$(sed -n 's/.*"record":"\([^"]*\)".*/\1/p' one.json)
case "$rec" in "$name@0_80"*) ;; *) fail "the record is named by the run and the trigger's time" "$rec" ;; esac
grep -q '"trigger":{"above":2000,"channel":"L1.a.i"' one.json || fail "the trigger said" "$(cat one.json)"
grep -q '"samples":4001' one.json || fail "0.1 s before and 0.3 s after, at 10 kHz: 4001 samples" "$(cat one.json)"
grep -q '"type":"AG"' one.json || fail "analyze finds the fault in the capture" "$(cat one.json)"
echo "ok    a capture waits for the run, triggers on |L1.a.i| > 2000 A, and analyze finds the AG fault in it"

# ---- a record like any other: the project has it, history says how it was taken, commands read it
"$ct" status | grep -q "records:   1" || fail "the project has the capture" "$("$ct" status)"
grep -q "^capture --live $name --on L1.a.i --above 2000 --pre 0.1 --post 0.3 --hold 0.3 --as $rec" .comtrader/history* \
    || fail "history keeps the capture" "$(cat .comtrader/history*)"
"$ct" stats "$rec.L1.a.i" --json | grep -q '"abs_max":4199.9' || fail "stats on the capture" "$("$ct" stats "$rec.L1.a.i" --json)"
"$ct" analyze "$rec" | grep -q "cleared" || fail "analyze on the capture" "$("$ct" analyze "$rec")"
grep -q '"groups":{"BUS1.v"' ".comtrader/signals/$rec/meta.json" || fail "the run's groups go with the capture"
echo "ok    the capture is a record of the project: status, history, stats and analyze read it, with its groups"

# ---- what analyze found is kept in the project, with the flags that give it again
grep -q "\"subject\":\"$rec\"" findings.jsonl || fail "the capture's analysis is a finding" "$(cat findings.jsonl)"
grep -q '"args":\["--v","BUS1.a.v,BUS1.b.v,BUS1.c.v","--i","L1.a.i,L1.b.i,L1.c.i"' findings.jsonl || fail "the finding says its channels" "$(cat findings.jsonl)"
# the channels given, for two places; a second record, so not the active one
( sleep 0.3; exec "$writer" "$ring" 10000 1.5 0.8 50 ) &
wpid=$!
"$ct" capture --live "$name" --on L1.a.i --above 2000 --timeout 10 --v BUS1.a.v,BUS1.b.v,BUS1.c.v --i L1.a.i,L1.b.i,L1.c.i \
    --v BUS1.a.v,BUS1.b.v,BUS1.c.v --i L1.b.i,L1.c.i,L1.a.i --z1 10,80 --z0 30,75 --json > two.json 2> err.txt || fail "--v and --i, twice" "$(cat two.json err.txt)"
wait "$wpid"; wpid=
grep -q '"analyze_more":\[{' two.json || fail "an analysis for each place given" "$(cat two.json)"
grep -q '"error"' two.json && fail "the channels given are the capture's" "$(cat two.json)"
[ "$(grep -c '"--z1","10,80","--z0","30,75"' findings.jsonl)" -ge 1 ] || fail "the finding keeps the line's data" "$(cat findings.jsonl)"
"$ct" capture --live "$name" --on L1.a.i --v A,B,C --v A,B,C --i A,B,C --timeout 1 > out.txt 2>&1 && fail "--v and --i not in pairs"
grep -q "go in pairs" out.txt || fail "--v and --i in pairs, said" "$(cat out.txt)"
echo "ok    the analysis is kept (findings.jsonl) with its flags; --v and --i say the channels, once for each place"

# ---- one after another (--follow), a change as the trigger, a dead time between them
"$writer" "$ring" 10000 1.5 0.8 50 &
wpid=$!
sleep 0.3
"$ct" capture --live "$name" --on L1.b.i --pre 0.01 --post 0.02 --hold 0.2 --follow --count 3 --timeout 10 --json > follow.jsonl 2> err.txt \
    || fail "--follow" "$(cat follow.jsonl err.txt)"
wait "$wpid"; wpid=
[ "$(grep -c '"ok":true' follow.jsonl)" = 3 ] || fail "--follow --count 3: a line each" "$(cat follow.jsonl)"
ts=$(sed -n 's/.*"frame":\([0-9]*\).*/\1/p' follow.jsonl | tr '\n' ' ')
set -- $ts
[ $(($2 - $1)) -ge 2000 ] && [ $(($3 - $2)) -ge 2000 ] || fail "--hold 0.2: 2000 frames between triggers at least" "$ts"
echo "ok    --follow: three captures, a line of JSON each, 0.2 s of dead time between them (frames $ts)"

# ---- what it refuses
"$writer" "$ring" 10000 1.5 &
wpid=$!
sleep 0.2
"$ct" capture --live "$name" --on Q.a.v --timeout 2 > out.txt 2>&1 && fail "a channel the run has not"
grep -q "no channel Q.a.v in the live run at $ring; there are: BUS1.a.v," out.txt || fail "the channels it has, said" "$(cat out.txt)"
"$ct" capture --live "$name" --on L1.a.i --pre 1 --post 1 --timeout 2 > out.txt 2>&1 && fail "a stretch longer than the ring keeps"
grep -q "the ring at $ring keeps 1.6384 s" out.txt || fail "how much the ring keeps, said" "$(cat out.txt)"
"$ct" capture --live "$name" --on L1.a.i --above 1e9 > out.txt 2>&1 && fail "a run that ends with no trigger"
grep -q "the run ended with no trigger on L1.a.i" out.txt || fail "a run that ended, said" "$(cat out.txt)"
wait "$wpid"; wpid=
# a ring left by a run that has ended: the capture waits for the next one
"$ct" capture --live "$name" --on L1.a.i --above 1e9 --timeout 0.5 > out.txt 2>&1 && fail "no trigger"
grep -q "has ended: waiting for the next one" out.txt || fail "an ended run: the next one is waited for" "$(cat out.txt)"
grep -q "no trigger on L1.a.i in 0.5 s" out.txt || fail "no trigger in the time given, said" "$(cat out.txt)"
echo "ok    refused: a channel the run has not, a stretch longer than the ring keeps; none before the run ended; an ended run waits for the next, up to --timeout"

rm -rf "$tmp" "$ring"
echo "all passed"
