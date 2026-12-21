#!/bin/sh
# `look` on a file, outside any project: the two pages, the fault's onset,
# and nothing left behind but the pages.
#   look_file.sh COMTRADER sel421_ag_fault.cfg
set -e
ct=$1; rec=$2
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
out=$("$ct" look "$rec" --json)
echo "$out" | grep -q '"onset":{"by":"delta","channel":"IAW","t":0.0925' || { echo "FAIL onset: $out" | head -c 400; exit 1; }
echo "$out" | grep -q '"shown":\["TRIP"' || { echo "FAIL key digitals"; exit 1; }
for f in sel421_ag_fault.look.png sel421_ag_fault.look.fault.png; do
    [ -s "$f" ] || { echo "FAIL no $f"; exit 1; }
done
"$ct" look "$rec" -o s.pdf >/dev/null; "$ct" look "$rec" --rate 500 -o r.pdf >/dev/null
[ "$(wc -c < r.pdf)" -lt "$(wc -c < s.pdf)" ] || { echo "FAIL --rate draws as much"; exit 1; }
if "$ct" look "$rec" --rate none -o s.pdf >/dev/null 2>&1; then echo "FAIL --rate none taken"; exit 1; fi
rm -f r.* s.*
[ "$(ls -A | wc -l)" -eq 2 ] || { echo "FAIL left behind:"; ls -A; exit 1; }
"$ct" soe "$rec" --summary | grep -q 'sel421_ag_fault.TRIP' || { echo "FAIL soe on the file"; exit 1; }
echo "ok    look and soe on a file, no project"

# samples: REC.CH and a bare CH alike; a name the record does not have,
# refused (it used to write the CSV without it)
mkdir p && cd p
"$ct" open "$rec" --as s > /dev/null && "$ct" select s -a IAW,VAY > /dev/null
"$ct" samples --ch s.IAW,VAY -o a.csv > /dev/null
[ "$(head -1 a.csv)" = "sample,time,relative_time,IAW,VAY" ] || { echo "FAIL samples s.IAW,VAY: $(head -1 a.csv)"; exit 1; }
"$ct" samples --ch IAW -o b.csv > /dev/null
[ "$(head -1 b.csv)" = "sample,time,relative_time,IAW" ] || { echo "FAIL samples IAW: $(head -1 b.csv)"; exit 1; }
if out=$("$ct" samples --ch s.NOPE -o c.csv 2>&1); then echo "FAIL samples took an unknown channel"; exit 1; fi
[ "$out" = "error: no channel NOPE in s; comtrader channels s lists its 14" ] || { echo "FAIL samples said: $out"; exit 1; }
[ -e c.csv ] && { echo "FAIL samples wrote c.csv"; exit 1; }
echo "ok    samples: REC.CH taken, an unknown channel refused"
