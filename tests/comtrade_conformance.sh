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
# an integer as N little-endian bytes: le VALUE N
le() {
    _n=$1; _k=0   # names of its own: sh has no local variables
    while [ $_k -lt "$2" ]; do printf "\\$(printf %03o $((_n & 255)))"; _n=$((_n >> 8)); _k=$((_k + 1)); done
}
# a one-analog, one-status .cfg: one NAME REV TYPE [RATE,LAST]
one() {
    if [ "$2" = 1991 ]; then
        printf 'ST,DEV\n2,1A,1D\n1,VA,A,,V,1,0,0,-32767,32767\n1,TRIP,0\n'
    else
        printf 'ST,DEV,%s\n2,1A,1D\n1,VA,A,,V,1,0,0,-32767,32767,1,1,P\n1,TRIP,,,0\n' "$2"
    fi | crlf > "$1.cfg"
    case "${4:-}" in 0,*) nrates=0 ;; *) nrates=1 ;; esac   # 0,LAST: no rate, the stamps give the times
    { printf '50\n%s\n%s\n' "$nrates" "${4:-1000,4}"
      if [ "$2" = 1991 ]; then printf '07/15/94,10:00:00.000000\n07/15/94,10:00:00.010000\n%s\n' "$3"
      else printf '15/07/2024,10:00:00.000000\n15/07/2024,10:00:00.010000\n%s\n1\n' "$3"; fi
      [ "$2" = 2013 ] && printf '0,0\n0,0\n'
    } | crlf >> "$1.cfg"
}
# VA's samples, one a line, as the store keeps them: values REC
values() { "$ct" select "$1" -a VA > /dev/null 2>&1; "$ct" samples --ch VA -o v.csv > /dev/null; tail -n +2 v.csv | cut -d, -f4 | tr '\n' ' '; }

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
"$ct" align --by abs-time | grep -q '  m~2: 0.005 s' || fail "second rate's place: $("$ct" align --by abs-time)"
cd ..
"$ct" look multi.cfg 2>&1 >/dev/null | grep -q 'sampled at 2 rates' || fail "look does not say the rates"
rm -f multi.look*.png
echo "ok    several sampling rates: a record of each"

# ---- 2013: an empty time stamp where the rate gives the times
one blank 2013 ASCII
printf '1,,10,0\n2,,20,0\n3,,30,0\n4,,40,1\n' | crlf > blank.dat
mkdir p2 && cd p2 && "$ct" open ../blank.cfg --as r > /dev/null
[ "$(values r)" = "10 20 30 40 " ] || fail "empty stamps: $(values r)"
cd ..
echo "ok    empty time stamps (2013)"

# ---- missing values: NaN, and said
one ma 1999 ASCII
printf '1,0,10,0\n2,1000,,0\n3,2000,30,0\n4,3000,40,0\n' | crlf > ma.dat
one m91 1991 ASCII
printf '1,0,10,0\n2,1000,99999,0\n3,2000,30,0\n4,3000,40,0\n' | crlf > m91.dat
one m99 1999 ASCII
printf '1,0,10,0\n2,1000,99999,0\n3,2000,30,0\n4,3000,40,0\n' | crlf > m99.dat
printf '\032' >> m99.dat
one m13 2013 ASCII
printf '1,0,10,0\n2,1000,,0\n3,2000,30,0\n4,3000,40,0\n' | crlf > m13.dat
one mb 1999 BINARY
{ for v in 10 -32768 30 40; do le 1 4; le 0 4; le $v 2; le 0 2; done; } > mb.dat
one m32 2013 BINARY32
{ for v in 10 -2147483648 30 40; do le 1 4; le 0 4; le $v 4; le 0 2; done; } > m32.dat
for r in ma m91 m99 m13 mb m32; do
    mkdir "p_$r" && cd "p_$r" && "$ct" open "../$r.cfg" --as r > /dev/null
    "$ct" select r -a VA 2> err.txt > /dev/null
    grep -q 'r.VA: 1 of 4 samples missing' err.txt || fail "$r: missing not said: $(cat err.txt)"
    [ "$(values r)" = "10 nan 30 40 " ] || fail "$r: $(values r)"
    cd ..
done
echo "ok    missing values (99999 in 1991 and 1999, empty, 0x8000, 0x80000000) read as NaN"

# ---- the writer: each revision as C37.111 writes it, read back
mkdir p3 && cd p3
"$ct" open ../mb.cfg --as r > /dev/null
"$ct" select r -a VA -d TRIP > /dev/null 2>&1
if "$ct" export --comtrade x --rev 2024 > /dev/null 2>&1; then fail "a revision C37.111 does not have was written"; fi
if "$ct" export --comtrade x --rev 1999 --dat float32 > /dev/null 2>&1; then fail "FLOAT32 written as 1999"; fi
for rev in 1991 1999 2013; do
    for dat in int16 ascii; do
        "$ct" export --comtrade "o$rev$dat" --rev "$rev" --dat "$dat" > /dev/null || fail "export $rev $dat"
        # read back in a project of its own (a directory under p3 would be p3's)
        mkdir "$dir/b$rev$dat" && cd "$dir/b$rev$dat"
        "$ct" open "$dir/p3/o$rev$dat.cfg" --as x > /dev/null
        [ "$(values x)" = "10 nan 30 40 " ] || fail "$rev $dat read back: $(values x)"
        cd "$dir/p3"
    done
done
tr -d '\r' < o1991ascii.cfg > c91
[ "$(sed -n 1p c91)" = "ST,DEV" ] || fail "1991's first line: $(sed -n 1p c91)"
[ "$(sed -n 3p c91 | tr ',' '\n' | wc -l)" -eq 10 ] || fail "1991's analog line: $(sed -n 3p c91)"
[ "$(sed -n 4p c91)" = "1,TRIP,0" ] || fail "1991's status line: $(sed -n 4p c91)"
[ "$(sed -n 8p c91)" = "07/15/24,10:00:00.000000" ] || fail "1991's date: $(sed -n 8p c91)"
[ "$(tail -n 1 c91)" = "ASCII" ] || fail "1991 has no time multiplier: $(tail -n 1 c91)"
tr -d '\r' < o1991ascii.dat | sed -n 2p | grep -q '^2,1000,99999,' || fail "1991's missing value"
tr -d '\r' < o1999ascii.dat | sed -n 2p | grep -q '^2,1000,99999,' || fail "1999's missing value"
[ "$(tail -c 1 o1999ascii.dat | od -An -tx1 | tr -d ' ')" = "1a" ] || fail "1999's ASCII .dat does not end with 0x1A"
tr -d '\r' < o2013ascii.dat | sed -n 2p | grep -q '^2,1000,,' || fail "2013's missing value"
cd ..
echo "ok    the writer: 1991, 1999, 2013 as the standard has them; others refused"

# ---- read from FLOAT32, written in 16 bits: quantized over the range, not a = 1
mkdir p4 && cd p4
one fl 2013 FLOAT32
# 0.25, -0.5, 0.75 and 1 as IEEE 754 single floats
{ for v in 1048576000 3204448256 1061158912 1065353216; do le 1 4; le 0 4; le $v 4; le 0 2; done; } > fl.dat
"$ct" open fl.cfg --as f > /dev/null
[ "$(values f)" = "0.25 -0.5 0.75 1 " ] || fail "FLOAT32 read: $(values f)"
"$ct" export f --comtrade i16 --rev 1999 > /dev/null
mkdir "$dir/b4" && cd "$dir/b4" && "$ct" open "$dir/p4/i16.cfg" --as g > /dev/null
v=$(values g)
for want in 0.25 -0.5 0.75 1; do
    echo "$v" | tr ' ' '\n' | awk -v w=$want 'BEGIN{ok=0} { d=$1-w; if (d<0) d=-d; if (d<1e-4) ok=1 } END{exit !ok}' \
        || fail "FLOAT32 in 16 bits: $v"
done
cd "$dir"
echo "ok    FLOAT32's values written in 16 bits over their range"

# ---- no sampling rate (nrates 0): the times are the stamps'
mkdir p5 && cd p5
# 4800 Hz, the stamps rounded to the microsecond (208 or 209 us apart)
one s48 1999 ASCII 0,960
awk 'BEGIN { for (i = 0; i < 960; i++) printf "%d,%d,%d,0\r\n", i + 1, int(i * 1e6 / 4800 + 0.5), i }' > s48.dat
"$ct" open s48.cfg --as r > out.txt || fail "nrates 0: $(cat out.txt)"
grep -q 'opened r: .* 960 samples @ 4800 Hz' out.txt || fail "nrates 0, 4800 Hz: $(cat out.txt)"
# 1000 Hz, then 250 Hz from the 11th sample: a record of each run
one s2 1999 ASCII 0,20
awk 'BEGIN { t = 0; for (i = 0; i < 20; i++) { printf "%d,%d,%d,0\r\n", i + 1, t, i; t += i < 9 ? 1000 : 4000 } }' > s2.dat
"$ct" open s2.cfg --as q > out.txt || fail "two steps: $(cat out.txt)"
grep -q 'opened q: .* 10 samples @ 1000 Hz' out.txt || fail "two steps, first: $(cat out.txt)"
grep -q 'opened q~2: .* 10 samples @ 250 Hz' out.txt || fail "two steps, second: $(cat out.txt)"
"$ct" info q~2 | grep -q 'start_time: *15/07/2024,10:00:00.013000' || fail "second step's start: $("$ct" info q~2)"
# stamps that do not go forward
one bad 1999 ASCII 0,3
printf '1,0,1,0\r\n2,1000,2,0\r\n3,1000,3,0\r\n' > bad.dat
if "$ct" open bad.cfg --as b > out.txt 2>&1; then fail "stamps that do not increase were taken"; fi
grep -q 'do not increase at sample 3' out.txt || fail "not said: $(cat out.txt)"
cd ..
echo "ok    no sampling rate: the rate the stamps show, a record of each step"

# ---- 2013's time_code: two clocks, one in UTC-5, aligned in UTC
mkdir p6 && cd p6
code() {   # code NAME TIME_CODE FIRST_SAMPLE_TIME: set a 2013 .cfg's time_code and first sample
    n=$(wc -l < "$1.cfg")
    awk -v n="$n" -v c="$2" -v t="$3" 'NR == n - 1 { $0 = c "," c "\r" } NR == 8 { $0 = "15/07/2024," t "\r" } 1' "$1.cfg" > x && mv x "$1.cfg"
}
for r in e w; do one $r 2013 ASCII; printf '1,0,1,0\r\n2,1000,2,0\r\n3,2000,3,0\r\n4,3000,4,0\r\n' > $r.dat; done
code e -5 10:00:00.000000
code w 0 15:00:00.002000
"$ct" open e.cfg --as e > /dev/null && "$ct" open w.cfg --as w > /dev/null
grep -q '"utc_offset":-18000' .comtrader/signals/e/meta.json || fail "time_code not read: $(cat .comtrader/signals/e/meta.json)"
"$ct" align --by abs-time > out.txt 2>&1
grep -q '  e: 0 s' out.txt && grep -q '  w: 0.002 s' out.txt || fail "UTC alignment: $(cat out.txt)"
# a record that does not tell its offset: the clocks as they read, and said
one o 1999 ASCII; printf '1,0,1,0\r\n2,1000,2,0\r\n3,2000,3,0\r\n4,3000,4,0\r\n' > o.dat
"$ct" open o.cfg --as o > /dev/null
"$ct" align --by abs-time > out.txt 2>&1
grep -q 'warning: e, w tell their clocks' out.txt || fail "mixed clocks not said: $(cat out.txt)"
"$ct" select e -a VA > /dev/null 2>&1 && "$ct" export e --comtrade ee > /dev/null
[ "$(tr -d '\r' < ee.cfg | tail -n 2 | head -n 1)" = "-5,-5" ] || fail "time_code not written back: $(tail -n 2 ee.cfg)"
cd ..
echo "ok    2013's time_code: records aligned in UTC, and written back"

# ---- what the standard lets be empty, and lines older than the revision
mkdir p7 && cd p7
crlf > old.cfg <<'X'
ST,DEV,1999
3,2A,1D
1,VA,A,,V,1,0,,,
2,VB,B,,V,2,0,0,-32767,32767,,,
1,TRIP,0

1
1000,4
15/07/2024,10:00:00.000000
15/07/2024,10:00:00.000000
ASCII
1
X
printf '1,0,1,2,0\r\n2,1000,2,3,1\r\n3,2000,3,4,1\r\n4,3000,4,5,0\r\n' > old.dat
"$ct" open old.cfg --as o > out.txt 2>&1 || fail "empty fields, 1991 lines in 1999: $(cat out.txt)"
"$ct" select o -a VA,VB -d TRIP > /dev/null 2>&1
"$ct" samples -o s.csv > /dev/null
[ "$(tail -n +2 s.csv | cut -d, -f5 | tr '\n' ' ')" = "4 6 8 10 " ] || fail "VB (a = 2): $(cat s.csv)"
"$ct" events o | grep -q 'TRIP (initial 0): \[0.001,1\] \[0.003,0\]' || fail "1991's status line in 1999: $("$ct" events o)"
# TT is not A + D; the .dat is short; a first line with an empty revision is 1991's
crlf > cut.cfg <<'X'
ST,DEV,
5,1A,1D
1,VA,A,,V,1,0,0,-32767,32767
1,TRIP,0
60
1
1000,6
07/15/24,10:00:00.000000
07/15/24,10:00:00.000000
BINARY
X
{ for i in 0 1 2 3; do le $((i + 1)) 4; le $((i * 1000)) 4; le $((i * 10)) 2; le 0 2; done; } > cut.dat
"$ct" open cut.cfg --as c > out.txt 2>&1 || fail "a short .dat: $(cat out.txt)"
grep -q 'warning: .*counts 5 channels, 1 analog and 1 status' out.txt || fail "TT not said: $(cat out.txt)"
grep -q 'warning: .*the .dat holds 4 samples, the .cfg counts 6: read 4' out.txt || fail "short .dat not said: $(cat out.txt)"
"$ct" info c | grep -q 'revision: *1991' || fail "empty revision: $("$ct" info c)"
grep -q 'opened c: .* 4 samples' out.txt || fail "short .dat's samples: $(cat out.txt)"
# stamps past 2^31 microseconds (a 36-minute record): unsigned
one big 1999 BINARY 0,3
{ for i in 0 1 2; do le $((i + 1)) 4; le $((3000000000 + i * 1000)) 4; le $((i + 1)) 2; le 0 2; done; } > big.dat
"$ct" open big.cfg --as g > out.txt 2>&1 || fail "stamps past 2^31: $(cat out.txt)"
grep -q 'opened g: .* 3 samples @ 1000 Hz' out.txt || fail "stamps past 2^31: $(cat out.txt)"
cd ..
echo "ok    empty non-critical fields, 1991's lines in later files, a short .dat, unsigned stamps"

# ---- the writer: BINARY32, an ASCII .cff, fields without commas, a long record
mkdir p8 && cd p8
"$ct" open ../mb.cfg --as r > /dev/null
"$ct" select r -a VA -d TRIP > /dev/null 2>&1
if "$ct" export --comtrade x --rev 1999 --dat int32 > /dev/null 2>&1; then fail "BINARY32 written as 1999"; fi
"$ct" export --comtrade i32 --dat int32 > /dev/null || fail "export int32"
grep -q 'BINARY32' i32.cfg || fail "no BINARY32 in the .cfg"
"$ct" export --cff a.cff --dat ascii > /dev/null || fail "an ASCII .cff"
grep -q -- '--- file type: DAT ASCII ---' a.cff || fail "the ASCII .cff's DAT line"
# a comma in the station's name: no comma in a COMTRADE field
# (no sed -i: macOS's takes it otherwise)
sed 's/"station":"ST"/"station":"S,T"/' .comtrader/signals/r/meta.json > meta.tmp && mv meta.tmp .comtrader/signals/r/meta.json
"$ct" export --comtrade c > /dev/null 2> err.txt
grep -q "warning: station 'S,T' written as 'S_T'" err.txt || fail "a comma not said: $(cat err.txt)"
[ "$(head -n 1 c.cfg | tr -d '\r')" = "S_T,DEV,2013" ] || fail "a comma written: $(head -n 1 c.cfg)"
cd "$dir"
for f in i32.cfg a.cff; do
    mkdir "r_$f" && cd "r_$f"
    "$ct" open "$dir/p8/$f" --as x > /dev/null || fail "$f read back"
    [ "$(values x)" = "10 nan 30 40 " ] || fail "$f read back: $(values x)"
    cd "$dir"
done
# 5000 s at 1 Hz: past what 32-bit microseconds hold, a time multiplier of 10
mkdir p9 && cd p9
one long 1999 ASCII 1,5000
awk 'BEGIN { for (i = 0; i < 5000; i++) printf "%d,%d,%d,0\r\n", i + 1, i, i % 100 }' > long.dat
"$ct" open long.cfg --as l > /dev/null && "$ct" select l -a VA -d TRIP > /dev/null 2>&1
"$ct" export --comtrade o > /dev/null || fail "export of a long record"
[ "$(tr -d '\r' < o.cfg | sed -n 11p)" = 10 ] || fail "time multiplier: $(sed -n 11p o.cfg)"
if "$ct" export --comtrade o91 --rev 1991 > /dev/null 2>&1; then fail "1991 took a record past its stamps"; fi
cd "$dir"
echo "ok    the writer: BINARY32, an ASCII .cff, no commas in a field, a time multiplier"

# ---- the optional files (.hdr, .inf) and 2013's time quality, in info
mkdir p10 && cd p10
one q 2013 ASCII
n=$(wc -l < q.cfg)
awk -v n="$n" 'NR == n { $0 = "4,0\r" } 1' q.cfg > x && mv x q.cfg
printf '1,0,1,0\r\n2,1000,2,0\r\n3,2000,3,0\r\n4,3000,4,0\r\n' > q.dat
printf 'Fault on the test line\r\nsecond line\r\n' > q.HDR
printf '[Public Record_Information]\r\nSource=test\r\n' > q.inf
"$ct" info q.cfg > out.txt || fail "info: $(cat out.txt)"
grep -q 'time_quality: *within 1 us (tmq 4)' out.txt || fail "time quality: $(cat out.txt)"
grep -q '^  Fault on the test line' out.txt || fail "the .hdr: $(cat out.txt)"
grep -q '^inf: .*q.inf' out.txt || fail "the .inf: $(cat out.txt)"
cd ..
echo "ok    .hdr, .inf and the time quality, in info"

# ---- 1999: a field may start with a space (5.3); a .dat split in .D00,
# .D01 (6.2); no .dat, said; 0x1A ends a short .dat (6.3)
mkdir p11 && cd p11
one sp 1999 ASCII
sed 's/^1,VA,A,,V,/1, VA, A,, kV,/' sp.cfg > x && mv x sp.cfg
printf '1,0,10,0\n2,1000,20,0\n3,2000,30,0\n4,3000,40,0\n' | crlf > sp.dat
mkdir a && cd a && "$ct" open ../sp.cfg --as r > /dev/null
"$ct" channels r > ch.txt 2>&1
grep -q '^A VA$' ch.txt || fail "a name with a space before it: $(cat ch.txt)"
[ "$(values r)" = "10 20 30 40 " ] || fail "a name with a space before it: $(values r)"
grep -q '"unit": *"kV"' .comtrader/signals/r/meta.json || fail "the unit kV, its space gone: $(grep -o '"unit": *"[^"]*"' .comtrader/signals/r/meta.json)"
cd ..
one split 1999 ASCII
printf '1,0,10,0\n2,1000,20,0\n' | crlf > split.D00
printf '3,2000,30,0\n4,3000,40,0\n' | crlf > split.D01
mkdir b && cd b && "$ct" open ../split.cfg --as r > out.txt 2>&1
# (in either case: a disk that does not tell the cases apart, as macOS's, gives the name it was asked for)
grep -qi 'in 2 parts, split.D00 to split.D01' out.txt || fail "the parts not said: $(cat out.txt)"
[ "$(values r)" = "10 20 30 40 " ] || fail "a .dat in parts: $(values r)"
cd ..
one nodat 1999 ASCII
mkdir c && cd c && "$ct" open ../nodat.cfg --as r > out.txt 2>&1 || true
grep -q 'no .dat beside' out.txt || fail "no .dat, not said: $(cat out.txt)"
cd ..
one short 1999 ASCII
{ printf '1,0,10,0\n2,1000,20,0\n3,2000,30,0\n' | crlf; printf '\032'; } > short.dat
mkdir d && cd d && "$ct" open ../short.cfg --as r > out.txt 2>&1
grep -q 'holds 3 samples' out.txt || fail "a short .dat with 0x1A: $(cat out.txt)"
[ "$(values r)" = "10 20 30 " ] || fail "a short .dat with 0x1A: $(values r)"
cd ..
cd ..
echo "ok    1999: a space before a field, a .dat in parts, no .dat, 0x1A"
