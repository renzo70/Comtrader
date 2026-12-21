#!/bin/sh
# Comtrader built on this computer, from its source, and installed for this
# user: Linux and macOS. It needs a C++20 compiler (g++ 11 or clang 14, or
# newer) and CMake 3.17 or newer, nothing else.
#
#     sh install.sh                 from a copy of the repository: builds that copy
#     curl -fsSL https://raw.githubusercontent.com/renzo70/Comtrader/master/install.sh | sh
#                                   downloads the source first
#
# Where it goes: ~/.local/bin/comtrader (COMTRADER_PREFIX=DIR for DIR/bin).
# Which source, when it downloads it: master (COMTRADER_REF=a branch or a tag).
# --test runs the tests (ctest) before installing.
set -eu

repo=https://github.com/renzo70/Comtrader
ref=${COMTRADER_REF:-master}
prefix=${COMTRADER_PREFIX:-$HOME/.local}
test=no
for a in "$@"; do
    case $a in
        --test) test=yes ;;
        -h|--help)
            echo "install.sh [--test]: builds Comtrader and installs it in ${prefix}/bin"
            echo "  COMTRADER_PREFIX=DIR  install in DIR/bin"
            echo "  COMTRADER_REF=REF     the branch or tag to download (when not run from a copy)"
            exit 0 ;;
        *) echo "install.sh: unknown option $a (--test, --help)" >&2; exit 2 ;;
    esac
done

say() { printf '%s\n' "$*"; }
fail() { printf 'install.sh: %s\n' "$*" >&2; exit 1; }

os=$(uname -s)
case $os in
    Darwin) need_cc="xcode-select --install"; need_cmake="brew install cmake (https://brew.sh), or the installer at https://cmake.org/download" ;;
    *) need_cc="sudo apt install g++   (Fedora: sudo dnf install gcc-c++)"; need_cmake="sudo apt install cmake   (Fedora: sudo dnf install cmake)" ;;
esac

# ---- what building needs
cxx=${CXX:-}
if [ -z "$cxx" ]; then
    for c in c++ g++ clang++; do
        if command -v "$c" >/dev/null 2>&1; then cxx=$c; break; fi
    done
fi
[ -n "$cxx" ] || fail "no C++ compiler here. Install one: $need_cc"
command -v cmake >/dev/null 2>&1 || fail "no CMake here. Install it: $need_cmake"
cm=$(cmake --version | sed -n 's/^cmake version \([0-9]*\)\.\([0-9]*\).*/\1 \2/p')
set -- $cm
if [ "${1:-0}" -lt 3 ] || { [ "${1:-0}" -eq 3 ] && [ "${2:-0}" -lt 17 ]; }; then
    fail "CMake $1.$2 is too old: 3.17 or newer is needed. $need_cmake"
fi

# a compiler that takes C++20 (said now, not after a minute of building)
probe=$(mktemp -d)
trap 'rm -rf "$probe"' EXIT
printf '#include <span>\n#include <bit>\nint main() { int a[2] = {1, 2}; std::span<int> s(a); return std::popcount(unsigned(s[0])) - 1; }\n' > "$probe/t.cpp"
"$cxx" -std=c++20 "$probe/t.cpp" -o "$probe/t" >/dev/null 2>&1 \
    || fail "$cxx does not compile C++20: g++ 11 or clang 14, or newer, is needed. $need_cc"

# ---- the source: this copy, or downloaded
# (read from a pipe, $0 is the shell, not this file: then it downloads)
here=
case $0 in
    *install.sh) here=$(cd "$(dirname "$0")" 2>/dev/null && pwd -P || true) ;;
esac
if [ -n "$here" ] && [ -f "$here/CMakeLists.txt" ] && [ -d "$here/Comtrader" ]; then
    src=$here
    say "building the source in $src"
else
    say "downloading the source ($repo, $ref)"
    url=$repo/archive/$ref.tar.gz
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL "$url" | tar xz -C "$probe" || fail "cannot download $url"
    elif command -v wget >/dev/null 2>&1; then
        wget -qO- "$url" | tar xz -C "$probe" || fail "cannot download $url"
    else
        fail "neither curl nor wget here to download the source"
    fi
    src=$(find "$probe" -maxdepth 2 -name CMakeLists.txt -exec dirname {} \; | head -1)
    [ -n "$src" ] || fail "the download holds no source"
fi

# ---- build, test, install
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)
build=$probe/build
say "building with $cxx ($jobs at a time): about a minute"
CXX=$cxx cmake -S "$src" -B "$build" -DCMAKE_BUILD_TYPE=Release >"$probe/configure.log" 2>&1 \
    || { cat "$probe/configure.log" >&2; fail "CMake could not configure the build (above)"; }
cmake --build "$build" -j "$jobs" >"$probe/build.log" 2>&1 \
    || { tail -40 "$probe/build.log" >&2; fail "the build failed (above)"; }
if [ "$test" = yes ]; then
    say "testing"
    ctest --test-dir "$build" --output-on-failure || fail "a test failed (above): nothing installed"
fi
cmake --install "$build" --prefix "$prefix" >/dev/null || fail "cannot install into $prefix"

bin=$prefix/bin
[ -x "$bin/comtrader" ] || fail "nothing was installed in $bin (a source older than its install rule?)"
say "installed: $bin/comtrader"
"$bin/comtrader" help 2>/dev/null | head -1
case ":$PATH:" in
    *":$bin:"*) say "try: comtrader help, and man comtrader" ;;
    *) say "$bin is not in your PATH: add it (export PATH=\"$bin:\$PATH\" in your shell's profile), or run $bin/comtrader" ;;
esac
