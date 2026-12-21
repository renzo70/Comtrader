#!/bin/sh
# A SEL compressed event report (.CEV): read it, check the quantities the
# relay computed against the same ones computed from its samples, draw it,
# and write it as COMTRADE.
set -e
# the PDF figures carry this date, so every run gives the same files
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-946684800}
cd "$(dirname "$0")"
ct=${COMTRADER:-../../build/comtrader}
rm -rf .comtrader out && mkdir out
$ct init
$ct open sel421_er.cev --as er
$ct info er
$ct channels er | head -16

# which of the 172 Relay Word bits change
$ct soe er --summary

# as COMTRADE, and back: the same samples
$ct select er -a IA,IB,IC,IG,VA,VB,VC,V1MEM,FREQ,PMV04,PMV05,PMV06 -d FIDEN,FSA,FSB,FSC,ER,PSV01,PSV02,PSV03
$ct export --comtrade out/sel421_er --freq 60
$ct open out/sel421_er.cfg --as cmt
$ct select cmt -a IA,IB,IC,IG,VA,VB,VC,V1MEM,FREQ,PMV04,PMV05,PMV06
$ct compare er cmt --ch all

# before the test fault and during it: a to ground (the zero sequence)
$ct phasor er.IA,IB,IC,VA,VB,VC --at 0.09
$ct phasor er.IA,IB,IC,VA,VB,VC --at 0.4
$ct sequence --abc er.IA,IB,IC --at 0.4
$ct sequence --abc er.VA,VB,VC --at 0.4

# the relay's own quantities (ERAQ: PMV04 = |3V2/3I2|, PMV05 its angle,
# PMV06 = PMV04 sin PMV05), against the negative-sequence impedance
# computed from the samples, in secondary ohms like the relay's
$ct phasor --series --abc er.VA,VB,VC --as V
$ct phasor --series --abc er.IA,IB,IC --as I
$ct impedance --loop 2 --secondary --v er.VA,VB,VC --i er.IA,IB,IC
$ct table er.PMV04,Z2_mag,PMV05,Z2_ang,PMV06,Z2_X --window 0.1,0.55 --dt 0.05 --transpose

# the report page: over the whole event, each phase as its RMS magnitude (a
# cycle of the cosine filter, every quarter cycle), not 36 cycles of sine
$ct phasor --series er.IA,IB,IC,IG,VA,VB,VC
$ct plot --spec report.json --window 0.06,0.66 -o out/sel421_er.png
$ct plot --spec report.json --window 0.06,0.66 -o out/sel421_er.pdf
