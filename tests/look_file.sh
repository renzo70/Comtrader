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
[ "$(ls -A | wc -l)" -eq 2 ] || { echo "FAIL left behind:"; ls -A; exit 1; }
"$ct" soe "$rec" --summary | grep -q 'sel421_ag_fault.TRIP' || { echo "FAIL soe on the file"; exit 1; }
echo "ok    look and soe on a file, no project"
