#!/bin/sh
# Read an ATP run in its binary .pl4 file, measure it and draw it: the
# IEEE PSRC 074 system with a phase-a-to-ground fault (psrc074.atp): the
# three phases at every bus and breaker, and what the CT and the CCVT of the
# line L3 relay at BUS3 give it.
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
$ct select psrc -a all

# a .pl4 file does not say the system frequency: give it.
# the three phases at every bus, before the fault (20 ms) and during it (45 ms)
for b in L1F3 BUS1 BUS2 BUS3; do
  $ct sequence --abc "psrc.V_${b}A,V_${b}B,V_${b}C" --at 0.02 --freq 60
  $ct sequence --abc "psrc.V_${b}A,V_${b}B,V_${b}C" --at 0.045 --freq 60
done
# the currents each end feeds into the fault, and the fault current
$ct phasor psrc.I_BUS1A_L1F1A,I_L1F7A_BUS2A,I_L3RBKA_L3F7A,I_L1F3A_FLT --at 0.045 --freq 60
$ct sequence --abc psrc.I_BUS1A_L1F1A,I_BUS1B_L1F1B,I_BUS1C_L1F1C --at 0.045 --freq 60
$ct sequence --abc psrc.I_L1F7A_BUS2A,I_L1F7B_BUS2B,I_L1F7C_BUS2C --at 0.045 --freq 60
$ct sequence --abc psrc.I_L3RBKA_L3F7A,I_L3RBKB_L3F7B,I_L3RBKC_L3F7C --at 0.045 --freq 60
# when each breaker pole stops conducting, and how long the fault lasts
$ct intervals psrc.I_BUS1A_L1F1A,I_BUS1B_L1F1B,I_BUS1C_L1F1C --above 50 --freq 60
$ct intervals psrc.I_L1F7A_BUS2A,I_L1F7B_BUS2B,I_L1F7C_BUS2C --above 50 --freq 60
$ct intervals psrc.I_L3RBKA_L3F7A,I_L3RBKB_L3F7B,I_L3RBKC_L3F7C --above 50 --freq 60
$ct intervals psrc.I_L1F3A_FLT --above 500 --freq 60

# what reaches the BUS3 relay: primary against secondary, phase a, before
# and during the fault; then the three CT secondaries in sequence components
$ct phasor psrc.V_BUS3A,V_L3RVTA,I_L3RBKA_L3F7A,I_L3RCTA_GND --at 0.02 --freq 60
$ct phasor psrc.V_BUS3A,V_L3RVTA,I_L3RBKA_L3F7A,I_L3RCTA_GND,I_L1F3A_FLT --at 0.05 --freq 60
$ct sequence --abc psrc.I_L3RCTA_GND,I_L3RCTB_GND,I_L3RCTC_GND --at 0.05 --freq 60

# peaks over the whole run
$ct stats psrc.I_L1F3A_FLT,I_BUS1A_L1F1A,I_L1F7A_BUS2A,I_L3RBKA_L3F7A,I_L3RCTA_GND,V_L3RVTA --metric abs_max

# the pages: the system, and the relay at BUS3
$ct plot --spec system.json --window 0,0.1 -o out/system.png
$ct plot --spec system.json --window 0,0.1 -o out/system.pdf
$ct plot --spec relay.json --window 0,0.1 -o out/relay.png
$ct plot --spec relay.json --window 0,0.1 -o out/relay.pdf
