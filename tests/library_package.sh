#!/bin/sh
# The libraries installed (cmake --install --component library), and another
# project built on them with find_package(Comtrader): a recorder that writes
# a fault with libcomtrade, an analysis of it with libcomtrader, and the
# command reading what the recorder wrote.
#   library_package.sh CMAKE BUILD_DIR RECORDER_SRC CXX COMTRADER
set -e
cmake=$1 build=$2 src=$3 cxx=$4 ct=$5
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
fail() { echo "FAIL $*"; exit 1; }

"$cmake" --install "$build" --component library --prefix "$dir/prefix" > "$dir/install.log" \
    || { cat "$dir/install.log"; fail "install"; }
for f in lib/libcomtrade.a lib/libcomtrader.a include/comtrader/io/ComtradeStream.hpp \
         include/comtrader/lib/Record.hpp lib/cmake/Comtrader/ComtraderConfig.cmake; do
    [ -f "$dir/prefix/$f" ] || { find "$dir/prefix" -type f | head -40; fail "no $f installed"; }
done
[ -f "$dir/prefix/include/comtrader/io/CfgText.hpp" ] && fail "the writers' own header installed"
[ -e "$dir/prefix/bin" ] && fail "the command installed with the libraries"
echo "ok    installed: the two libraries, their headers, find_package's files"

"$cmake" -S "$src" -B "$dir/b" -DCMAKE_PREFIX_PATH="$dir/prefix" -DCMAKE_CXX_COMPILER="$cxx" \
    -DCMAKE_BUILD_TYPE=Release > "$dir/configure.log" 2>&1 || { cat "$dir/configure.log"; fail "configure"; }
"$cmake" --build "$dir/b" > "$dir/build.log" 2>&1 || { cat "$dir/build.log"; fail "build"; }
echo "ok    another project built on them"

out=$("$dir/b/recorder" "$dir/fault") || fail "recorder: $out"
case "$out" in *"fault.cfg: 449 samples, the trigger at sample 129"*) ;; *) fail "recorder said: $out" ;; esac
echo "ok    the recorder wrote: ${out#"$dir/"}"
out=$("$dir/b/analysis" "$dir/fault.cfg") || fail "analysis: $out"
case "$out" in "AG fault, 100.0 ms long") ;; *) fail "analysis said: $out" ;; esac
echo "ok    the analysis read it: $out"
out=$(cd "$dir" && "$ct" info fault.cfg) || fail "comtrader info: $out"
case "$out" in *TEST\ BAY*RECORDER*) ;; *) fail "comtrader info said: $out" ;; esac
echo "ok    comtrader reads it"
echo "all passed"
