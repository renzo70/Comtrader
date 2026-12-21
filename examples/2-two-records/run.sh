#!/bin/sh
# Two records of a SEL-421, 47 minutes apart, of a phase-a-to-b fault that
# looks the same in both: a report page of each, then the two side by side.
set -e
# the PDF figures carry this date, so every run gives the same files
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-946684800}
cd "$(dirname "$0")"
ct=${COMTRADER:-../../build/comtrader}
rm -rf .comtrader out && mkdir out
$ct init
$ct open sel421_ab_1705.cfg --as f1
$ct open sel421_ab_1752.cfg --as f2
$ct info f1
$ct info f2
$ct select f1 -a VAY,VBY,VCY,IAW,IBW,ICW
$ct select f2 -a VAY,VBY,VCY,IAW,IBW,ICW

# which of the 416 digital channels change, in each
$ct soe f1 --summary
$ct soe f2 --summary

# before the fault (50 ms) and during it (150 ms): the same magnitudes,
# the angles 30.2 degrees apart in both
$ct phasor f1.VAY,IAW f2.VAY,IAW --at 0.05
$ct phasor f1.VAY,IAW f2.VAY,IAW --at 0.15

# 30.2 degrees at 50 Hz is 1.68 ms: put f2 on f1's time
$ct align --set f2 --offset 0.00168
$ct phasor f1.VAY,IAW f2.VAY,IAW --at 0.15

# the fault: no zero sequence, V2 as large as V1 -- a to b, no ground
$ct sequence --abc f1.IAW,IBW,ICW --at 0.15
$ct sequence --abc f1.VAY,VBY,VCY --at 0.15
$ct sequence --abc f2.IAW,IBW,ICW --at 0.15

# for each record: the sequence components and the m of the three phase
# loops, as the relay's mho elements measure them (line angle 76.01 deg,
# secondary ohms, to compare with its reaches), every quarter cycle
for r in f1 f2; do
  $ct phasor --series --abc $r.VAY,VBY,VCY --as V
  $ct phasor --series --abc $r.IAW,IBW,ICW --as I
  for loop in ab bc ca; do
    $ct impedance --loop $loop --mho 76.01 --secondary --v $r.VAY,VBY,VCY --i $r.IAW,IBW,ICW
  done
  # and the a-b loop at every sample (1/40 cycle), for its m at the trip:
  # the quarter-cycle series holds a value for 5 ms
  $ct impedance --loop ab --mho 76.01 --secondary --v $r.VAY,VBY,VCY --i $r.IAW,IBW,ICW --stride 0.025 --as mABt
done

# m of the a-b loop at each trip, and where it was before
$ct impedance --loop ab --mho 76.01 --secondary --v f1.VAY,VBY,VCY --i f1.IAW,IBW,ICW --at 0.2995
$ct impedance --loop ab --mho 76.01 --secondary --v f2.VAY,VBY,VCY --i f2.IAW,IBW,ICW --at 0.29818
$ct table f1.mAB f2.mAB --window 0.08,0.3 --dt 0.01 --transpose

# the elements of both records, in one sequence of events
$ct soe --ch HSDQF,32QF,F32P,32QR,Z3P,Z1P,TRIP,3PO

# a report page of each record (one spec: its channels name no record,
# --record says whose), and the two records side by side
$ct plot --spec report.json --record f1 -o out/report_1705.png
$ct plot --spec report.json --record f1 -o out/report_1705.pdf
$ct plot --spec report.json --record f2 -o out/report_1752.png
$ct plot --spec report.json --record f2 -o out/report_1752.pdf
$ct plot --spec fig_compare.json -o out/two_records.png
$ct plot --spec fig_compare.json -o out/two_records.pdf
