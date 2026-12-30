#!/bin/sh
# comtrader check: a record held against its revision of C37.111. What the
# program writes conforms, in each revision and each type of .dat; a record
# with one thing off is said to be off, with the thing and where it is; and
# what the reader takes anyway, written again by the program, conforms.
#   comtrade_check.sh COMTRADER EXAMPLES
set -u
ct=$1
examples=$2
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir" || exit 1
fail() { echo "FAIL  $1"; [ -n "${2-}" ] && echo "$2"; exit 1; }
crlf() { sed 's/$/\r/'; }

# ---- a good record, by hand: 1999, ASCII, two analog and two status channels
good() {
    crlf > "$1.cfg" <<'EOF'
SUB,REC1,1999
4,2A,2D
1,VA,A,,kV,0.01,0,0,-32767,32767,132000,115,P
2,IA,A,,A,0.1,0,0,-32767,32767,1200,5,P
1,TRIP,,,0
2,52A,,,1
50
1
1000,6
15/07/2024,10:00:00.000000
15/07/2024,10:00:00.002000
ASCII
1
EOF
    crlf > "$1.dat" <<'EOF'
1,0,100,-200,0,1
2,1000,110,-210,0,1
3,2000,120,-220,0,1
4,3000,130,-230,1,1
5,4000,140,-240,1,0
6,5000,150,-250,1,0
EOF
}
# conforms NAME, and off NAME 'what it says' [severity]
conforms() {
    out=$("$ct" check "$1.cfg" 2>&1); rc=$?
    [ $rc -eq 0 ] || fail "$1 conforms (exit $rc)" "$out"
    echo "$out" | grep -q '^conforms: 0 errors, 0 warnings' || fail "$1: no error, no warning" "$out"
}
off() {
    out=$("$ct" check "$1.cfg" 2>&1); rc=$?
    echo "$out" | grep -q "^  ${3:-error} .*$2" || fail "$1: ${3:-error} with '$2'" "$out"
    if [ "${3:-error}" = error ]; then
        [ $rc -eq 1 ] || fail "$1 does not conform: exit 1, not $rc" "$out"
        echo "$out" | grep -q '^does not conform' || fail "$1: said not to conform" "$out"
    else
        [ $rc -eq 0 ] || fail "$1 has no error: exit 0, not $rc" "$out"
    fi
}
# change NAME 'sed script' [cfg|dat]: the good record with one thing changed
change() { good "$1"; sed "$2" "$1.${3:-cfg}" > t && mv t "$1.${3:-cfg}"; }

good ok; conforms ok

# ---- the .cfg
change tt '2s/^4,/5,/';                     off tt 'tt.cfg:2 .*5 channels, and 2 analog with 2 status are 4'
change fields '3s/,P\r$/\r/';               off fields 'fields.cfg:3 .*analog channel 1 has 12 fields, 13 in 1999'
change unit '4s/,A,0.1/,,0.1/';             off unit 'unit.cfg:4 .*analog channel 2 (IA) has no unit'
change number '4s/^2,/3,/';                 off number 'number.cfg:4 .*numbered .3.'
change ps '3s/,P\r$/,X\r/';                 off ps "ps.cfg:3 .*'X' where P"
change range '3s/-32767,32767/32767,-32767/'; off range 'range.cfg:3 .*is above the greatest'
change state '5s/,0\r$/,2\r/';              off state "state.cfg:5 .*normal state '2' is 0 or 1"
change date '10s/15\/07\/2024/15\/13\/2024/'; off date 'date.cfg:10 .*month 13'
change hour '10s/10:00:00/10:61:00/';       off hour 'hour.cfg:10 .*minute 61'
change type '12s/ASCII/TEXT/';              off type "type.cfg:12 .*'TEXT' is none of ASCII, BINARY"
change late '12s/ASCII/FLOAT32/';           off late 'late.cfg:12 .*FLOAT32 is a type of 2013'
change rev '1s/1999/2001/';                 off rev "rev.cfg:1 .*'2001' is none of C37.111's"
change short '13d';                         off short 'ends before the stamps. multiplier'
change decimals '10s/00\.000000/00.000/';   off decimals 'decimals.cfg:10 .*3 decimals, six in 1999' warning
change lf 's/\r$//';                        off lf 'lines end with a line feed alone' warning
change more '13s/$/\nmore\r/';              off more 'more.cfg:14 .*1 more line than a .cfg of 1999 has' warning
change twice '4s/,IA,/,VA,/';               off twice "analog name 'VA' is given to 2 channels" note

# ---- the .dat against the .cfg
change count '6d' dat;                      off count 'holds 5 samples, and the .cfg counts 6'
change seq '4s/^4,/7,/' dat;                off seq 'seq.dat:4 .*sample 4 is numbered 7'
change back '4s/,3000,/,1500,/' dat;        off back 'stamp of sample 4 is before'
change columns '3s/,0,1\r$/,0\r/' dat;      off columns 'columns.dat:3 .*line 3 has 5 fields, .* has 6'
change bit '3s/,0,1\r$/,0,2\r/' dat;        off bit '1 status values are neither 0 nor 1'
change text '3s/,120,/,abc,/' dat;          off text '1 analog values are not numbers'
good rate   # stamps 1250 us apart: 800 Hz
awk -F, 'BEGIN{OFS=","} {$2=(NR-1)*1250; print}' rate.dat > t && mv t rate.dat
off rate 'stamps do not follow the sampling rate: sample .* (the stamps advance as at 800 Hz)'
change limits '3s/-32767,32767/-125,125/';  off limits '3 values of VA are outside the range the .cfg gives it (-125 to 125), the first at sample 4' warning
change gone 's/x/x/'; rm gone.dat;          off gone 'no .dat beside the .cfg'
change missing '3s/,120,/,99999,/' dat;     off missing '1 analog values are marked missing' note

# ---- what the program writes conforms: each revision, each type of .dat
mkdir w && cd w
"$ct" init > /dev/null
"$ct" open "$examples/1-comtrade/sel421_ag_fault.cfg" --as r > /dev/null || fail "open the example"
"$ct" select r -a IAW,IBW,ICW,VAY,VBY,VCY -d all > /dev/null || fail "select"
for form in 1991:ascii 1991:int16 1999:ascii 1999:int16 2013:ascii 2013:int16 2013:int32 2013:float32; do
    rev=${form%:*}; dat=${form#*:}
    "$ct" export --comtrade "o_${rev}_$dat" --rev "$rev" --dat "$dat" > /dev/null 2>&1 || fail "export $form"
    conforms "o_${rev}_$dat"
done
"$ct" export --cff o_cff.cff > /dev/null 2>&1 || fail "export --cff"
out=$("$ct" check o_cff.cff 2>&1) || fail "the .cff conforms" "$out"
echo "$out" | grep -q '^o_cff.cff: C37.111-2013' || fail "the .cff: its revision" "$out"
# a binary .dat cut short
head -c 1000 o_1999_int16.dat > cut.dat; cp o_1999_int16.cfg cut.cfg
off cut 'not a whole number of samples'
cd ..

# ---- a record that is off, read and written again, conforms
change bad '4s/,A,0.1/,,0.1/'; sed '10s/00\.000000/00.000/' bad.cfg > t && mv t bad.cfg
"$ct" check bad.cfg > /dev/null 2>&1 && fail "bad.cfg is off"
mkdir f && cd f
"$ct" init > /dev/null
"$ct" open ../bad.cfg --as b > /dev/null 2>&1 || fail "the reader takes bad.cfg"
"$ct" select b -a all -d all > /dev/null || fail "select bad"
"$ct" export --comtrade fixed --rev 1999 > /dev/null 2>&1 || fail "export bad"
conforms fixed
cd ..

# ---- several records, JSON, a file that is not there
out=$("$ct" check ok.cfg unit.cfg 2>&1); [ $? -eq 1 ] || fail "two records, one off: exit 1" "$out"
out=$("$ct" check ok.cfg --json) || fail "check --json"
echo "$out" | grep -q '"conforms":true' && echo "$out" | grep -q '"revision":"1999"' && echo "$out" | grep -q '"found":6' \
    || fail "check --json: conforms, revision, samples" "$out"
out=$("$ct" check unit.cfg --json); [ $? -eq 1 ] || fail "check --json of a record that is off: exit 1"
echo "$out" | grep -q '"conforms":false' && echo "$out" | grep -q '"severity":"error"' && echo "$out" | grep -q '"clause":"5.3.3"' \
    && echo "$out" | grep -q '"line":4' || fail "check --json: the finding, its clause and its line" "$out"
"$ct" check nothing.cfg > /dev/null 2>&1; [ $? -eq 2 ] || fail "a file that is not there: exit 2"
echo "comtrade_check: ok"
