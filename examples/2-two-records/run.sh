#!/bin/sh
# Two records of a SEL-421, 47 minutes apart, of the same phase-a-to-b fault:
# what is the same, what is not, and where the relay tripped -- twice.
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

# the elements of both records, in one sequence of events
$ct soe --ch HSDQF,32QF,32QR,Z3P,Z1P,TRIP,3PO

# the impedance the a-b loop measures, every quarter cycle, and at each trip
$ct impedance --loop ab --v f1.VAY,VBY,VCY --i f1.IAW,IBW,ICW
$ct impedance --loop ab --v f2.VAY,VBY,VCY --i f2.IAW,IBW,ICW
$ct impedance --loop ab --v f1.VAY,VBY,VCY --i f1.IAW,IBW,ICW --at 0.2995
$ct impedance --loop ab --v f2.VAY,VBY,VCY --i f2.IAW,IBW,ICW --at 0.29818
$ct table f1.Zab_mag,Zab_ang f2.Zab_mag,Zab_ang --window 0.09,0.3 --dt 0.02 --transpose

# the figures: in time, and on the R-X plane
$ct plot --spec fig_time.json --window 0.06,0.44 -o out/two_records.png
$ct plot --spec fig_time.json --window 0.06,0.44 -o out/two_records.pdf
$ct plot --spec fig_rx.json --window 0.125,0.375 -o out/two_records_rx.png
$ct plot --spec fig_rx.json --window 0.125,0.375 -o out/two_records_rx.pdf
