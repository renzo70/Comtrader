#!/bin/sh
# Convert ATP's binary .pl4 file to COMTRADE, every channel, and check the
# record read back against the .pl4, sample by sample. The run is the one of
# ../3-pl4 (the IEEE PSRC 074 system with a phase-a-to-ground fault).
set -e
# the PDF page carries this date, so every run gives the same file
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-946684800}
cd "$(dirname "$0")"
ct=${COMTRADER:-../../build/comtrader}
rm -rf .comtrader out && mkdir out
$ct init

# the .pl4 file, every channel
$ct open ../3-pl4/psrc074.pl4 --as psrc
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

# for older tools: the 1999 revision with 16-bit samples, half the size.
# Each sample is within half a step of the .pl4, 1/65532 of the channel's
# peak: it passes within 2e-5 of the peak, and its phasors are the same
$ct export --comtrade out/psrc074_1999 --freq 60 --rev 1999 --dat int16
$ct open out/psrc074_1999.cfg --as c99
$ct select c99 -a "$all"
$ct compare psrc c99 --ch all --rtol 2e-5
$ct phasor c99.V_L3RVTA,I_L3RCTA_GND --at 0.05

# the record stands on its own: a report page of the BUS1 terminal, from the
# .cfg file alone (no project, no --freq)
v=V_BUS1A,V_BUS1B,V_BUS1C; i=I_BUS1A_L1F1A,I_BUS1B_L1F1B,I_BUS1C_L1F1C
$ct report out/psrc074.cfg --v $v --i $i -o out/report.png
$ct report out/psrc074.cfg --v $v --i $i -o out/report.pdf
