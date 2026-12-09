#!/bin/sh
# Read an ATP run in its binary .pl4 file, measure it and draw it: the
# IEEE PSRC 074 system with a phase-a-to-ground fault (psrc074.atp), seen by
# the CT and the CCVT of the line L3 relay at BUS3.
set -e
# the PDF figure carries this date, so every run gives the same file
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-946684800}
cd "$(dirname "$0")"
ct=${COMTRADER:-../../build/comtrader}
rm -rf .comtrader out && mkdir out
$ct init
$ct open psrc074.pl4 --as psrc
$ct info psrc
$ct channels psrc
$ct select psrc -a V_BUS3A,V_BUS3B,V_BUS3C,V_L3RVTA,V_L3RVTB,V_L3RVTC,I_L3RBKA_L3F7A,I_L3RCTA_GND,I_L3RCTB_GND,I_L3RCTC_GND,I_L1F3A_FLT

# a .pl4 file does not say the system frequency: give it.
# primary and secondary at BUS3, phase a, before the fault (20 ms) and during it (50 ms)
$ct phasor psrc.V_BUS3A,V_L3RVTA,I_L3RBKA_L3F7A,I_L3RCTA_GND --at 0.02 --freq 60
$ct phasor psrc.V_BUS3A,V_L3RVTA,I_L3RBKA_L3F7A,I_L3RCTA_GND,I_L1F3A_FLT --at 0.05 --freq 60

# what reaches the relay, in sequence components, during the fault
$ct sequence --abc psrc.I_L3RCTA_GND,I_L3RCTB_GND,I_L3RCTC_GND --at 0.05 --freq 60

# peaks over the whole run
$ct stats psrc.I_L1F3A_FLT,I_L3RCTA_GND,V_L3RVTA --metric abs_max

# the figure
$ct plot --spec fig.json --window 0,0.1 -o out/psrc074.png
$ct plot --spec fig.json --window 0,0.1 -o out/psrc074.pdf
