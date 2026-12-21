#!/bin/sh
# A phase-a-to-ground fault recorded by a SEL-421 (COMTRADE 1999, 50 Hz,
# 2 kHz): the relay's own phasors checked, its elements in order, the figure.
set -e
# the PDF figure carries this date, so every run gives the same file
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-946684800}
cd "$(dirname "$0")"
ct=${COMTRADER:-../../build/comtrader}
rm -rf .comtrader out && mkdir out
$ct init
$ct open sel421_ag_fault.cfg --as sel
$ct info sel
$ct select sel -a IAW,IBW,ICW,VAY,VBY,VCY

# phasors before the fault (one cycle, full DFT)
$ct phasor sel.IAW,VAY --at 0.06

# during the fault, with the cosine filter the relay uses: a series every
# quarter cycle, tabulated from the trigger on
$ct phasor --series sel.IAW,VAY --filter cosine --stride 0.25
$ct table sel.IAW_mag,VAY_mag --window 0.1,0.16 --dt 0.005 --transpose

# the sequence of events: first which of the 360 digital channels change,
# then, for the twelve drawn, every change in order
$ct soe sel --summary
$ct soe sel --ch FIDEN,FSA,32GF,Z1G,TRIP,OUT101,KEY,IN101,52AA1,52AB1,52AC1,3PO

# the figure, 40 ms before the trigger to 160 ms after
$ct plot --spec fig.json --window 0.06,0.26 -o out/sel421_ag_fault.png
$ct plot --spec fig.json --window 0.06,0.26 -o out/sel421_ag_fault.pdf

# the report: what analyze concludes on top (the fault, its onset, the
# trip, the clearing), then the waveforms and the elements, from 3 cycles
# before the onset to 3 after the last change; its spec, out/report.json
$ct report sel --digitals FIDEN,32GF,Z1G,TRIP,KEY,52AA1,3PO -o out/report.pdf
$ct report sel --digitals FIDEN,32GF,Z1G,TRIP,KEY,52AA1,3PO -o out/report.png

# for a paper: one IEEE column (3.5 in), no header, 40 ms before the
# trigger to 160 ms after
$ct plot --spec fig_ieee.json --window 0.06,0.26 -o out/sel421_ag_fault_ieee.pdf
$ct plot --spec fig_ieee.json --window 0.06,0.26 -o out/sel421_ag_fault_ieee.png
