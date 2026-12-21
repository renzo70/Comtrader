#!/bin/sh
# The viewer: a project with the record of ../1-comtrade, its analysis kept
# (analyze --save), then the page taken in a browser with no window: what it
# shows when it opens, the fault with two cursors and the table, and a second
# record opened in the terminal while the page is open, with a tab of its own.
# The pictures need node 22 or later and Firefox (as the viewer's test does).
# To look yourself: ./run.sh, then `comtrader view` here.
set -e
cd "$(dirname "$0")"
ct=${COMTRADER:-../../build/comtrader}
rm -rf .comtrader findings.jsonl out && mkdir out
$ct init
$ct open ../1-comtrade/sel421_ag_fault.cfg --as sel
$ct analyze sel --save
# the same numbers the table gives at cursor A
$ct phasor sel.VAY,IAW --at 0.1525
node shots.js "$ct" out
