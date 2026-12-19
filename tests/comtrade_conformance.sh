#!/bin/sh
# COMTRADE as C37.111 writes it (1991, 1999, 2013): small records made here,
# each with what the standard allows and a reader may miss.
#   comtrade_conformance.sh COMTRADER
set -e
ct=$1
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
fail() { echo "FAIL $*"; exit 1; }
crlf() { sed 's/$/\r/'; }   # C37.111 ends every line with CR LF

# ---- several sampling rates (nrates 2): a record of each rate
crlf > multi.cfg <<'EOF'
ST,DEV,1999
2,1A,1D
1,VA,A,,V,1,0,0,-32767,32767,1,1,P
1,TRIP,,,0
50
2
1000,4
500,8
15/07/2024,10:00:00.000000
15/07/2024,10:00:00.010000
ASCII
1
EOF
crlf > multi.dat <<'EOF'
1,0,10,0
2,1000,20,0
3,2000,30,0
4,3000,40,0
5,5000,50,0
6,7000,60,1
7,9000,70,1
8,11000,80,1
EOF
mkdir p1 && cd p1
"$ct" open ../multi.cfg --as m > out.txt || fail "open of two rates: $(cat out.txt)"
grep -q 'opened m: .* 4 samples @ 1000 Hz' out.txt || fail "first rate: $(cat out.txt)"
grep -q 'opened m~2: .* 4 samples @ 500 Hz' out.txt || fail "second rate: $(cat out.txt)"
"$ct" info m~2 | grep -q 'start_time: *15/07/2024,10:00:00.005000' || fail "second rate's start: $("$ct" info m~2)"
"$ct" select m -a all > /dev/null
"$ct" select m~2 -a all -d all > /dev/null
"$ct" events m~2 | grep -q 'TRIP (initial 0): \[0.002,1\]' || fail "second rate's digital: $("$ct" events m~2)"
"$ct" samples -o s.csv > /dev/null
[ "$(sed -n 2p s.csv | cut -d, -f4)" = 10 ] || fail "first rate's samples: $(cat s.csv)"
cd ..
"$ct" look multi.cfg 2>&1 >/dev/null | grep -q 'sampled at 2 rates' || fail "look does not say the rates"
rm -f multi.look*.png
echo "ok    several sampling rates: a record of each"
