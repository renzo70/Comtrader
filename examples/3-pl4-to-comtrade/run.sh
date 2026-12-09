#!/bin/sh
# Convert ATP's binary .pl4 file to COMTRADE, every channel, and check the
# record read back against the .pl4, sample by sample. The run is the one of
# ../2-pl4 (the IEEE PSRC 074 system with a phase-a-to-ground fault).
set -e
cd "$(dirname "$0")"
ct=${COMTRADER:-../../build/comtrader}
rm -rf .comtrader out && mkdir out
$ct init

# the .pl4 file, every channel
$ct open ../2-pl4/psrc074.pl4 --as psrc
all=$($ct channels psrc | awk '{print $2}' | paste -sd, -)
$ct select psrc -a "$all"

# to COMTRADE 2013, float32. A .pl4 file does not say the system frequency,
# and the .cfg must: give it
$ct export --comtrade out/psrc074 --freq 60

# read back and compared with the .pl4, channel by channel
$ct open out/psrc074.cfg --as cmt
$ct info cmt
$ct select cmt -a "$all"
$ct compare psrc cmt --ch all

# the record carries the frequency now: no --freq
$ct phasor cmt.V_L3RVTA,I_L3RCTA_GND --at 0.05
