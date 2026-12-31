#!/bin/sh
# comtrader view: what the server hands out, and what it refuses.
#     view_serve.sh COMTRADER EXAMPLES_DIR [RING_WRITER]
# Needs curl; without it the test is passed over.
set -u
ct=$1
examples=$2
command -v curl >/dev/null 2>&1 || { echo "ok    (no curl here: not run)"; exit 0; }
fail() { echo "FAIL  $1"; [ -n "${2-}" ] && echo "      $2"; [ -n "$pid" ] && kill "$pid" 2>/dev/null; rm -rf "$tmp" "${away-}" "${ring-}"; exit 1; }
# wait for the server just started to print its address in out.txt
started() {
    for k in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do
        grep -q '"url"' out.txt 2>/dev/null && return 0
        sleep 0.1
    done
    return 1
}
# (its real path: on macOS /var is /private/var, the path a project has)
tmp=$(cd "$(mktemp -d)" && pwd -P)
pid=
cd "$tmp" || exit 1

# a page of its own, so the test does not depend on the one built in
printf '<!DOCTYPE html><title>t</title>the page\n' > page.html

"$ct" init >/dev/null
"$ct" open "$examples/1-comtrade/sel421_ag_fault.cfg" --as sel >/dev/null
# and one opened by a relative name: the page has it in the project's directory
cp "$examples/1-comtrade/sel421_ag_fault.cfg" rel.cfg
cp "$examples/1-comtrade/sel421_ag_fault.dat" rel.dat
"$ct" open rel.cfg >/dev/null

# outside a project and with no file: said, not served (a directory of its
# own: one inside the project would find it)
away=$(mktemp -d)
( cd "$away" && "$ct" view --no-browser --page "$tmp/page.html" >/dev/null 2>"$tmp/err.txt" </dev/null & p=$!
  ( sleep 5; kill $p 2>/dev/null ) & wait $p ) && fail "view with nothing to show should fail"
grep -q "no record's file given" err.txt || fail "the reason, with nothing to show" "$(cat err.txt)"
( "$ct" view nosuch --no-browser --page page.html >/dev/null 2>err.txt </dev/null & p=$!
  ( sleep 5; kill $p 2>/dev/null ) & wait $p ) && fail "view of an unknown record should fail"
grep -q "it has: rel, sel" err.txt || fail "an unknown record: the ones there are" "$(cat err.txt)"

rm -f out.txt
"$ct" view --no-browser --json --port 0 --page page.html > out.txt 2>err.txt &
pid=$!
started
url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
[ -n "$url" ] || fail "no address printed" "$(cat out.txt err.txt)"
base=${url%%/\?*}
key=${url##*k=}
case "$base" in http://127.0.0.1:*) ;; *) fail "the address is this computer's" "$url" ;; esac

# the page, to anyone on this computer
[ "$(curl -s "$base/")" = "$(cat page.html)" ] || fail "the page"

# the manifest: the project's own files and the record's
man=$(curl -s "$base/api/manifest?k=$key")
echo "$man" | grep -q '"mode":"project"' || fail "manifest: a project" "$man"
echo "$man" | grep -q "$tmp/.comtrader/session.json" || fail "manifest: session.json" "$man"
echo "$man" | grep -q "sel421_ag_fault.dat" || fail "manifest: the record's .dat" "$man"
echo "$man" | grep -q "\"path\":\"$tmp/rel.cfg\"" || fail "manifest: a file opened by a relative name, in the project's directory" "$man"
stamp=$(echo "$man" | sed -n 's/.*"stamp":"\([0-9a-f]\{16\}\)".*/\1/p')
[ -n "$stamp" ] || fail "manifest: a stamp" "$man"

# a file of the manifest, byte for byte
curl -s "$base/api/file?k=$key&path=$tmp/.comtrader/session.json" | cmp -s - .comtrader/session.json || fail "a file of the project"
curl -s "$base/api/file?k=$key&path=$examples/1-comtrade/sel421_ag_fault.dat" | cmp -s - "$examples/1-comtrade/sel421_ag_fault.dat" \
    || fail "the record's .dat"

# what it refuses: no key, a wrong one, a file that is not the project's, a
# request that would write, a name that is not this computer's
code() { curl -s -o /dev/null -w '%{http_code}' "$@"; }
[ "$(code "$base/api/manifest")" = 403 ] || fail "no key: 403"
[ "$(code "$base/api/manifest?k=0000")" = 403 ] || fail "a wrong key: 403"
[ "$(code "$base/api/file?k=$key&path=/etc/hostname")" = 404 ] || fail "a file outside the project: 404"
[ "$(code "$base/api/file?k=$key&path=$tmp/.comtrader/../page.html")" = 404 ] || fail "a path that climbs out: 404"
[ "$(code -X POST "$base/api/manifest?k=$key")" = 405 ] || fail "POST: 405"
[ "$(code -H 'Host: example.org' "$base/api/manifest?k=$key")" = 403 ] || fail "another host name: 403"
[ "$(code "$base/nothing")" = 404 ] || fail "an unknown address: 404"

# wait: answers when the project changes
( sleep 0.6; "$ct" select sel -a IAW >/dev/null ) &
now=$(curl -s -m 20 "$base/api/wait?k=$key&v=$stamp")
echo "$now" | grep -q '"stamp":"' || fail "wait answers" "$now"
echo "$now" | grep -q "\"stamp\":\"$stamp\"" && fail "wait answers with the new stamp" "$now"
curl -s "$base/api/manifest?k=$key" | grep -q "IAW.f32" || fail "the manifest has the channel selected meanwhile"

# the command wrote nothing: the project's files are those the commands left
kill "$pid" 2>/dev/null
wait "$pid" 2>/dev/null
pid=
[ -z "$(find . -newer out.txt -type f ! -path './.comtrader/*' ! -name err.txt ! -name out.txt)" ] || fail "view left files behind"

# --spec: the page laid out as a figure; a spec that cannot be read is said at once
printf '{"axes": [{"type": "analog", "signals": [{"ref": "VA"}]}]}' > fig.json
printf '{"title": "no axes"}' > bad.json
( "$ct" view --spec bad.json --no-browser --page page.html >/dev/null 2>err.txt </dev/null & p=$!
  ( sleep 5; kill $p 2>/dev/null ) & wait $p ) && fail "view --spec of a spec with no axes should fail"
grep -q 'bad.json: it has no "axes"' err.txt || fail "--spec: the reason" "$(cat err.txt)"
rm -f out.txt
"$ct" view --spec fig.json --no-browser --json --port 0 --page page.html > out.txt 2>err.txt &
pid=$!
started
url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
[ -n "$url" ] || fail "--spec: no address printed" "$(cat out.txt err.txt)"
base=${url%%/\?*}
key=${url##*k=}
man=$(curl -s "$base/api/manifest?k=$key")
echo "$man" | grep -q '"layout":{"axes":\[{"signals":\[{"ref":"VA"}\],"type":"analog"}\]}' || fail "--spec: the manifest carries the layout" "$man"
stamp=$(echo "$man" | sed -n 's/.*"stamp":"\([^"]*\)".*/\1/p')
# the layout edited: the page is told, and has it
( sleep 0.6; printf '{"axes": [{"type": "analog", "signals": [{"ref": "VB"}]}]}' > fig.json ) &
now=$(curl -s -m 20 "$base/api/wait?k=$key&v=$stamp")
echo "$now" | grep -q "\"stamp\":\"$stamp\"" && fail "--spec: wait answers when the layout changes" "$now"
curl -s "$base/api/manifest?k=$key" | grep -q '"ref":"VB"' || fail "--spec: the manifest has the layout as edited"
# broken while it is served: said in the manifest, the server goes on
printf '{"axes": [' > fig.json
curl -s "$base/api/manifest?k=$key" | grep -q '"layout_error":"fig.json: ' || fail "--spec: a layout broken meanwhile is said" "$(curl -s "$base/api/manifest?k=$key")"
kill "$pid" 2>/dev/null
wait "$pid" 2>/dev/null
pid=

# a record's file, outside any project
cd "$away" || exit 1
rm -f out.txt
"$ct" view "$examples/3-pl4/psrc074.pl4" --no-browser --json --port 0 --page "$tmp/page.html" > out.txt 2>err.txt &
pid=$!
started
url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
[ -n "$url" ] || fail "a file: no address printed" "$(cat out.txt err.txt)"
man=$(curl -s "${url%%/\?*}/api/manifest?k=${url##*k=}")
echo "$man" | grep -q '"mode":"files"' || fail "a file: mode" "$man"
echo "$man" | grep -q '"as":"psrc074"' || fail "a file: its name as a record" "$man"
[ ! -d .comtrader ] || fail "a file: no project made beside it"
kill "$pid" 2>/dev/null
wait "$pid" 2>/dev/null
pid=

# a live run (with the ring's test writer): what it is, and its frames
writer=${3-}
if [ -n "$writer" ] && [ -x "$writer" ] && [ -d /dev/shm ]; then
    ring=/dev/shm/openhil.ct-serve-$$
    "$ct" view --live "$ring" sel --no-browser --page "$tmp/page.html" >/dev/null 2>err.txt </dev/null && fail "live and records together should fail"
    grep -q "not the two together" err.txt || fail "live and records together: the reason" "$(cat err.txt)"
    rm -f out.txt
    "$ct" view --live "$ring" --no-browser --json --port 0 --page "$tmp/page.html" > out.txt 2>err.txt &
    pid=$!
    started
    url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
    [ -n "$url" ] || fail "live: no address printed" "$(cat out.txt err.txt)"
    base=${url%%/\?*}
    key=${url##*k=}
    grep -q '"mode":"live"' out.txt || fail "live: mode" "$(cat out.txt)"
    # before the run: the page is told to wait, not refused
    curl -s "$base/api/live/info?k=$key" | grep -q '"error":"no live run' || fail "live: no run yet" "$(curl -s "$base/api/live/info?k=$key")"
    [ "$(code "$base/api/live/stream?k=$key")" = 404 ] || fail "live: no stream before the run"
    [ "$(code "$base/api/live/info")" = 403 ] || fail "live: no key: 403"
    # a ring its writer has not finished making (its size, no magic yet): no run yet, and the server goes on
    head -c 8192 /dev/zero > "$ring"
    curl -s "$base/api/live/info?k=$key" | grep -q '"error":"no live run' || fail "live: a half-made ring is a run not started" "$(curl -s "$base/api/live/info?k=$key")"
    [ "$(code "$base/api/live/stream?k=$key")" = 404 ] || fail "live: no stream from a half-made ring"
    curl -s "$base/api/manifest?k=$key" | grep -q '"mode":"live"' || fail "live: the server is still there after a half-made ring"
    # and view started at that moment waits for the run, as it does before the program starts
    (cd "$tmp" && timeout 5 "$ct" view --live "$ring" --no-browser --port 0 > half.txt 2>&1; true)
    grep -q "not started yet" "$tmp/half.txt" || fail "live: view started on a half-made ring waits" "$(cat "$tmp/half.txt")"
    : > "$ring"
    curl -s "$base/api/live/info?k=$key" | grep -q '"error":"no live run' || fail "live: a ring just made, empty, is a run not started"
    # a ring a program of another version left there: a run not started yet, said with its version
    { printf 'OHILRING\001\000\000\000'; head -c 8180 /dev/zero; } > "$ring"
    curl -s "$base/api/live/info?k=$key" | grep -q '"error":"no live run of version 2 at .*: the ring there is of version 1"' \
        || fail "live: a ring of another version is a run not started" "$(curl -s "$base/api/live/info?k=$key")"
    (cd "$tmp" && timeout 5 "$ct" view --live "$ring" --no-browser --port 0 > old.txt 2>&1; true)
    grep -q "not started yet: the page waits for it (the ring there is of version 1)" "$tmp/old.txt" \
        || fail "live: view started on a ring of another version waits, and says why" "$(cat "$tmp/old.txt")"
    # something else under that name is said to be so
    head -c 8192 /dev/urandom > "$ring"
    curl -s "$base/api/live/info?k=$key" | grep -q '"error":".*is not a live ring' || fail "live: a file that is not a ring" "$(curl -s "$base/api/live/info?k=$key")"
    rm -f "$ring"
    "$writer" "$ring" 2000 3 -1 60 &
    wpid=$!
    sleep 0.7
    info=$(curl -s "$base/api/live/info?k=$key")
    echo "$info" | grep -q '"name":"bench"' || fail "live: the run's name" "$info"
    echo "$info" | grep -q '"dt":0.0005' || fail "live: its step" "$info"
    echo "$info" | grep -q '"frequency":60' || fail "live: its frequency" "$info"
    echo "$info" | grep -q '{"group":"L1.i","kind":2,"label":"L1.c.i","member":"c","set":"ac3","unit":"A"}' || fail "live: its channels, what each one is" "$info"
    echo "$info" | grep -q '"state":"running"' || fail "live: running" "$info"
    # a second of its frames, from half a second back: blocks of 40 bytes and rows of 6 values, in order
    curl -s -m 1 "$base/api/live/stream?k=$key&back=0.5" -o stream.bin
    size=$(wc -c < stream.bin)
    [ "$size" -gt 100000 ] || fail "live: a second of the stream (2000 frames of 48 bytes a second, and half a second back)" "$size bytes"
    [ "$(head -c 4 stream.bin)" = "OHB1" ] || fail "live: the stream starts with a block"
    wait $wpid
    sleep 0.3
    curl -s "$base/api/live/info?k=$key" | grep -q '"state":"ended"' || fail "live: the run ended"
    [ "$(code "$base/api/file?k=$key&path=$ring")" = 404 ] || fail "live: the ring is not a file to hand out"
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    pid=
    rm -f "$ring"
    echo "ok    view --live: the run, its frames, and the wait before it starts"
fi

# a process bus (with the test writer of a capture that grows, beside the ring's): the stream, and its frames
busw=
[ -n "$writer" ] && busw=$(dirname "$writer")/test_bus_writer
if [ -n "$busw" ] && [ -x "$busw" ]; then
    cap=$tmp/bus.pcap
    "$ct" view --bus "$cap" sel --no-browser --page "$tmp/page.html" >/dev/null 2>err.txt </dev/null && fail "a bus and records together should fail"
    grep -q "not the two together" err.txt || fail "a bus and records together: the reason" "$(cat err.txt)"
    "$ct" view --sv MU01 --no-browser --page "$tmp/page.html" >/dev/null 2>err.txt </dev/null && fail "--sv without --bus should fail"
    grep -q "it goes with --bus" err.txt || fail "--sv without --bus: the reason" "$(cat err.txt)"
    rm -f out.txt
    "$ct" view --bus "$cap" --no-browser --json --port 0 --page "$tmp/page.html" > out.txt 2>err.txt &
    pid=$!
    started
    url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
    [ -n "$url" ] || fail "bus: no address printed" "$(cat out.txt err.txt)"
    base=${url%%/\?*}
    key=${url##*k=}
    curl -s "$base/api/manifest?k=$key" | grep -q '"live":{"bus":true' || fail "bus: the manifest says it is one" "$(curl -s "$base/api/manifest?k=$key")"
    # before the capture is there, and while it has no frame: the page is told to wait
    sleep 0.4
    curl -s "$base/api/live/info?k=$key" | grep -q '"error":"no capture at ' || fail "bus: no capture yet" "$(curl -s "$base/api/live/info?k=$key")"
    [ "$(code "$base/api/live/stream?k=$key")" = 404 ] || fail "bus: no stream before the capture"
    # something that is no capture under that name: said, and the server goes on
    head -c 4096 /dev/urandom > "$cap"
    sleep 0.6
    curl -s "$base/api/live/info?k=$key" | grep -q '"error":".*not a capture' || fail "bus: a file that is not a capture" "$(curl -s "$base/api/live/info?k=$key")"
    rm -f "$cap"
    # MU01 at 4000 Hz for 3 s: its rate sent, a frame lost and two out of order each second, MU02 and a GOOSE beside it
    "$busw" "$cap" 4000 3 -1 rlo2g &
    wpid=$!
    sleep 1.2
    info=$(curl -s "$base/api/live/info?k=$key")
    echo "$info" | grep -q '"name":"MU01"' || fail "bus: the stream's name" "$info"
    echo "$info" | grep -q '"dt":0.00025' || fail "bus: its step" "$info"
    echo "$info" | grep -q '{"group":"V","label":"VC","member":"c","set":"ac3","unit":"V"}' || fail "bus: its channels, what each one is" "$info"
    echo "$info" | grep -q '"rate_from":"smpRate"' || fail "bus: where its rate is from" "$info"
    echo "$info" | grep -q '"variant":"F4000S1I4U4"' || fail "bus: its variant (61869-9)" "$info"
    echo "$info" | grep -q '"others":\["MU02 (APPID 0x4001)"\]' || fail "bus: the stream not followed, named" "$info"
    echo "$info" | grep -q '"synchronized":true' || fail "bus: synchronized" "$info"
    echo "$info" | grep -q '"state":"running"' || fail "bus: running" "$info"
    # a second of its frames, from half a second back: blocks of 40 bytes and rows of 8 values
    curl -s -m 1 "$base/api/live/stream?k=$key&back=0.5" -o stream.bin
    size=$(wc -c < stream.bin)
    [ "$size" -gt 300000 ] || fail "bus: a second of the stream (4000 frames of 64 bytes a second, and half a second back)" "$size bytes"
    [ "$(head -c 4 stream.bin)" = "OHB1" ] || fail "bus: the stream starts with a block"
    wait $wpid
    sleep 0.3
    info=$(curl -s "$base/api/live/info?k=$key")
    echo "$info" | grep -q '"head":12000' || fail "bus: every sample, to the last (3 s at 4000 Hz)" "$info"
    echo "$info" | grep -q '"lost":3,' || fail "bus: the three frames lost" "$info"
    echo "$info" | grep -q '"out_of_order":3,' || fail "bus: the three that came late, put in their place" "$info"
    echo "$info" | grep -q '"goose_frames":6' || fail "bus: the GOOSE counted, not shown yet" "$info"
    # the capture begun again (the program that writes it started again): another run
    run1=$(echo "$info" | sed -n 's/.*"run":"\([^"]*\)".*/\1/p')
    "$busw" "$cap" 4800 1 -1 r &
    wpid=$!
    wait $wpid
    sleep 0.8
    info=$(curl -s "$base/api/live/info?k=$key")
    run2=$(echo "$info" | sed -n 's/.*"run":"\([^"]*\)".*/\1/p')
    [ -n "$run2" ] && [ "$run1" != "$run2" ] || fail "bus: the capture begun again is another run" "$run1 $run2"
    echo "$info" | grep -q '"head":4800' || fail "bus: the new capture's samples, at its rate" "$info"
    [ "$(code "$base/api/file?k=$key&path=$cap")" = 404 ] || fail "bus: the capture is not a file to hand out"
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    pid=
    # a stream asked for by its name; one that is not there is said, with those there are
    rm -f out.txt
    "$ct" view --bus "$cap" --sv MU09 --no-browser --json --port 0 --page "$tmp/page.html" > out.txt 2>err.txt &
    pid=$!
    started
    url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
    base=${url%%/\?*}
    key=${url##*k=}
    sleep 0.5
    curl -s "$base/api/live/info?k=$key" | grep -q "\"error\":\"no stream 'MU09' in .* yet (there are: MU01 (APPID 0x4000))\"" \
        || fail "bus: a stream that is not there" "$(curl -s "$base/api/live/info?k=$key")"
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    pid=
    # the standard input, as tcpdump -w - gives it: followed, and its end is the run's
    rm -f out.txt
    # (six seconds of it: a slow computer still finds it running a second and a half in)
    "$busw" - 4800 6 -1 2 | "$ct" view --bus - --sv MU02 --no-browser --json --port 0 --page "$tmp/page.html" > out.txt 2>err.txt &
    pid=$!
    started
    url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
    base=${url%%/\?*}
    key=${url##*k=}
    sleep 1.5
    info=$(curl -s "$base/api/live/info?k=$key")
    echo "$info" | grep -q '"name":"MU02"' || fail "bus, the standard input: the stream asked for" "$info"
    echo "$info" | grep -q '"rate_from":"smpCnt.s wrap"' || fail "bus, the standard input: its rate, where smpCnt wraps" "$info"
    echo "$info" | grep -q '"state":"running"' || fail "bus, the standard input: running" "$info"
    for k in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31 32 33 34 35 36 37 38 39 40; do
        info=$(curl -s "$base/api/live/info?k=$key")
        echo "$info" | grep -q '"state":"ended"' && break
        sleep 0.25
    done
    echo "$info" | grep -q '"state":"ended"' || fail "bus, the standard input: its end is the run's" "$info"
    echo "$info" | grep -q '"head":28800' || fail "bus, the standard input: every sample" "$info"
    pkill -P $$ -f "view --bus -" 2>/dev/null
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    pid=
    # the GOOSE beside the stream: a protection's, simulated, that stops after its trip (a fault at 1 s)
    rm -f out.txt
    "$busw" - 4000 3 1.0 rtsh | "$ct" view --bus - --no-browser --json --port 0 --page "$tmp/page.html" > out.txt 2>err.txt &
    pid=$!
    started
    url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
    base=${url%%/\?*}
    key=${url##*k=}
    for k in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31 32 33 34 35 36 37 38 39 40 41 42 43 44 45 46 47 48; do
        info=$(curl -s "$base/api/live/info?k=$key")
        echo "$info" | grep -q '"state":"ended"' && break
        sleep 0.25
    done
    echo "$info" | grep -q '"state":"ended"' || fail "bus, GOOSE: the run ended" "$info"
    ev=$(curl -s "$base/api/live/events?k=$key&from=0")
    echo "$ev" | grep -q '"digitals":\[{"initial":0,"name":"IED1_TRIP.1"},{"initial":0,"name":"IED1_TRIP.4"}\]' || fail "bus, GOOSE: its booleans, and how the run found them" "$ev"
    # the pickup 20.3 ms after the fault and the trip 45.1 ms after it: where their messages say, not on a sample
    echo "$ev" | grep -q '"events":\[\[1,1\.020[23][0-9]*,1\],\[0,1\.045[01][0-9]*,1\]\]' || fail "bus, GOOSE: each change, with the time it was made" "$ev"
    echo "$ev" | grep -q '"state_changes":2,' || fail "bus, GOOSE: two changes of state (what is said again is none)" "$ev"
    echo "$ev" | grep -q '"messages":9,' || fail "bus, GOOSE: its messages" "$ev"
    echo "$ev" | grep -q '"simulation":true' || fail "bus, GOOSE: simulated, said" "$ev"
    echo "$ev" | grep -q '"silent":true' || fail "bus, GOOSE: none for more than twice its time allowed to live (400 ms), said" "$ev"
    echo "$ev" | grep -q '"lapses":0,' || fail "bus, GOOSE: and no lapse between two messages" "$ev"
    ev=$(curl -s "$base/api/live/events?k=$key&from=1")
    echo "$ev" | grep -q '"events":\[\[0,1\.045[01][0-9]*,1\]\],"from":1,' || fail "bus, GOOSE: the changes from one on" "$ev"
    # the stream's blocks carry the stamp that says there is something to ask for
    curl -s --max-time 1 "$base/api/live/stream?k=$key&back=1" > stream.bin
    [ "$(od -An -tu4 -j36 -N4 stream.bin | tr -d ' ')" -gt 0 ] 2>/dev/null || fail "bus, GOOSE: the stamp in a block of the stream" "$(od -An -tu4 -N40 stream.bin)"
    pkill -P $$ -f "view --bus -" 2>/dev/null
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    pid=
    echo "ok    view --bus: the stream, its frames, the capture begun again, the standard input, and the GOOSE beside it"

    # an interface heard (Linux, and where this user may: the loopback, with the frames the test writer sends on it)
    if [ "$(uname -s)" = Linux ] && "$busw" @lo 4000 0 2>/dev/null; then
        "$ct" view --bus ct-none0 --no-browser --page "$tmp/page.html" >/dev/null 2>err.txt </dev/null && fail "a bus that is no interface and no capture should fail"
        grep -q "no interface of that name here (there are: .*lo" err.txt || fail "no such interface: the reason, with those there are" "$(cat err.txt)"
        rm -f out.txt
        "$ct" view --bus lo --no-browser --json --port 0 --page "$tmp/page.html" > out.txt 2>err.txt &
        pid=$!
        started
        url=$(sed -n 's/.*"url":"\([^"]*\)".*/\1/p' out.txt)
        [ -n "$url" ] || fail "bus, an interface: no address printed" "$(cat out.txt err.txt)"
        base=${url%%/\?*}
        key=${url##*k=}
        curl -s "$base/api/live/info?k=$key" | grep -q '"error":"no Sampled Values in interface lo yet"' || fail "bus, an interface: nothing heard yet" "$(curl -s "$base/api/live/info?k=$key")"
        # the capability that opened the socket is let go: the server runs without it
        cap=$(sed -n 's/^CapEff:[[:space:]]*//p' /proc/$pid/status)
        [ -n "$cap" ] && [ "$(( (0x$cap >> 13) & 1 ))" = 0 ] || fail "bus, an interface: CAP_NET_RAW let go once the socket is open" "CapEff $cap"
        "$busw" @lo 4000 3 1.0 rlo2t &
        wpid=$!
        sleep 1.2
        info=$(curl -s "$base/api/live/info?k=$key")
        echo "$info" | grep -q '"name":"MU01"' || fail "bus, an interface: the stream's name" "$info"
        echo "$info" | grep -q '"path":"lo"' || fail "bus, an interface: where it is heard" "$info"
        echo "$info" | grep -q '"state":"running"' || fail "bus, an interface: running" "$info"
        wait $wpid
        sleep 0.4
        info=$(curl -s "$base/api/live/info?k=$key")
        echo "$info" | grep -q '"head":12000' || fail "bus, an interface: every sample, to the last (3 s at 4000 Hz)" "$info"
        echo "$info" | grep -q '"lost":3,' || fail "bus, an interface: the three frames lost" "$info"
        echo "$info" | grep -q '"out_of_order":3,' || fail "bus, an interface: the three that came late" "$info"
        echo "$info" | grep -q '"duplicate":0,' || fail "bus, an interface: none twice (the loopback shows each going and coming)" "$info"
        echo "$info" | grep -q '"goose_frames":12' || fail "bus, an interface: the GOOSE counted (6 every half second, 2 changes, each said again twice)" "$info"
        ev=$(curl -s "$base/api/live/events?k=$key&from=0")
        echo "$ev" | grep -q '"events":\[\[1,1\.020[23][0-9]*,1\],\[0,1\.045[01][0-9]*,1\]\]' || fail "bus, an interface: the GOOSE's changes, with the time each was made" "$ev"
        # (this very talk with the server goes over the loopback: none of it is handed to the program)
        echo "$info" | grep -q '"other_frames":0' || fail "bus, an interface: only Sampled Values and GOOSE are handed over" "$info"
        kill "$pid" 2>/dev/null
        wait "$pid" 2>/dev/null
        pid=
        echo "ok    view --bus IFACE: the loopback heard, its frames, its GOOSE, and the capability let go"
    else
        echo "ok    (view --bus IFACE: no interface to listen to here, or no permission: not run)"
    fi
fi

cd /
rm -rf "$tmp" "$away"
echo "ok    view: the page, the project's files, and the refusals"
