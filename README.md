# Comtrader

The workspace where a power-system transient is studied: the records of a
disturbance, whether a relay or a recorder wrote them or a simulation
produced them, brought into one project, measured, compared, concluded
on, and drawn.

**Every record, one model.** COMTRADE (IEEE C37.111, 1991, 1999 and 2013, also the 2013 single `.cff` file), the
SEL compressed event report (`.CEV`, with the relay's own summary,
quantities and settings), ATP `.pl4` files (binary and ASCII), a PSCAD
run's output (`.inf` and `.out`), PowerFactory's export of a simulation's
results, tables of samples in text (CSV), MATLAB files (`.mat`) and captures of a
process bus (`.pcap`, `.pcapng`: IEC 61850 Sampled Values and GOOSE) are read into one canonical
store, one file per channel, in physical units.
Everything else works on that store, whatever the record came from.

**A study, not a viewer.** A project holds as many records as the event
needs: from both ends of a line, or a field record beside its simulation.
On them Comtrader measures what protection work asks for: phasors with
the full-cycle or the cosine filter, harmonics, sequence components,
power, apparent impedance of any loop and the distance a mho element
measures, peaks and RMS, digital timing
and the sequence of events. It also
compares two records sample by sample, with a verdict.

**Looked at in the browser.** `comtrader view` opens the project's
records in a page: zoom, pan, two cursors, the values under them and the
phasors of the cycle that ends at the cursor. The page carries Comtrader
itself, compiled to WebAssembly, so what it shows is what the commands
compute; opened from the disk with no server, it reads the files dropped
on it and nothing leaves the computer.

**Kept like a git repository.** `comtrader init` creates a `.comtrader/`
folder, each command records what it did in its history, and the records
themselves are never modified. Conclusions go to
`findings.jsonl`, each with its evidence and its source. A person returning
tomorrow, or an agent starting fresh, reads what was found and how.

**Made to be driven by a person or by a program.** Each command is one
short process: text for a person, `--json` for a program, errors on stderr,
exit codes. It composes with the shell (`jq`, `xargs`, globbing) as git
does.

**Written from the ground up, on no library.** Comtrader is plain C++20
and its standard library. Everything is its own code, about 20,000 lines: the COMTRADE
reader and writer (also the 2013 single `.cff`), the `.CEV`, `.pl4`, PSCAD, PowerFactory, CSV and `.mat` readers (the decompression a `.mat` needs too), the JSON it keeps its state in, the
phasor filters, sequence components, power and impedance, fault location, the alignment of records by the fault itself, the zip of a store, the
command line, and the whole plot: axes, ticks, legends, digital bars and
the band of events, and the drawing itself: the PDF, SVG and PNG files
written directly, the fonts read from their own bytes and embedded as
subsets (the text stays text), the anti-aliased rasterizer and the
compression the PNG needs. There is no plotting or drawing library, no
font library, no JSON library, no numerical library and no Boost.
So it builds wherever a C++20 compiler does: Linux, macOS and Windows,
checked on each push, and the same code runs in the browser as WebAssembly.

**Output that leaves the project.** COMTRADE records (2013 or 1999, float32
or int16) for relay test sets and other tools, CSV, and figures for a paper
(PDF, PNG, SVG) laid out by a JSON spec.

## Examples

Each example in [examples/](examples) runs from the record to the final
output with one script (`run.sh`), and keeps that output beside it.

| | |
|---|---|
| [**1. A COMTRADE record**](examples/1-comtrade): a phase-a-to-ground fault recorded by a SEL-421, read and measured. Comtrader's cosine-filter phasors give the values the relay reported (1733 A and 63.32 kV against 1732 A and 63.32 kV), and its sequence of events, twelve of its 360 digital channels from fault identification to the three poles open, lines up with the waveforms. | ![](examples/1-comtrade/out/sel421_ag_fault.png) |
| [**2. Two records of one relay**](examples/2-two-records): two SEL-421 records, 47 minutes apart, of an a-b fault that looks the same in both, in one project: a report page of each, the two aligned on the wave by their phasors, their elements merged in one sequence of events, and the distance its mho elements measured (m) followed through the fault. m is inside zone 1 75 ms before zone 1 trips, in both: what it waited for was the forward direction. | ![](examples/2-two-records/out/two_records.png) |
| [**3. An ATP `.pl4` file**](examples/3-pl4): the IEEE PSRC 074 system with a ground fault, read from ATP's binary `.pl4` file and measured: the three phases at every bus in sequence components, the current each end feeds, when each breaker pole clears, and what reaches the relay at BUS3. | ![](examples/3-pl4/out/system.png) |
| [**4. From `.pl4` to COMTRADE**](examples/4-pl4-to-comtrade): the same run converted to a COMTRADE record and checked: all 36 channels identical to the `.pl4`, sample by sample. | |
| [**5. A SEL `.CEV` file**](examples/5-sel-cev): a relay's compressed event report, read with its summary, its own quantities and its settings: an SEL-421 on a test set, checking its negative-sequence directional element. The Z2 the relay computed and the Z2 Comtrader computes from the same samples agree to the third digit (2.42 Ω at −91°); the event is then written as COMTRADE and read back identical. | ![](examples/5-sel-cev/out/sel421_er.png) |
| [**6. The viewer**](examples/6-view): `comtrader view`, the records in the browser with what `analyze` concluded beside them: two cursors and a table with the values at each, the same numbers as the terminal; a record opened in the terminal appears in the open page, and tabs keep the channels looked at together. The page only reads: the project is not written. | ![](examples/6-view/out/open.png) |

## Install

Comtrader is built on your own computer from its source, in about a
minute: it needs a C++20 compiler and CMake, nothing else. A script checks
for them, builds, and installs the command for you alone (no administrator
rights). Then `comtrader help` lists the commands and `comtrader help
analyze` tells one.

### With your agent

An agent that runs commands on your computer (Claude Code, Codex, Gemini
CLI, ...) can install it for you, compiler included, with no administrator
rights. Tell it:

```
Install Comtrader for me, without administrator rights, as its README says:
https://github.com/renzo70/Comtrader#with-your-agent
Before you run its install script, read it and tell me if anything in it
looks unsafe.
```

The last sentence is worth keeping for anything an agent installs: the
script is then downloaded, read and only then run, not piped straight into
a shell. `install.sh` (about 100 lines) and `install.ps1` (about 150) say
what they download, from where, and where they put it; you can read them
yourself too.

What it does, and what you can do yourself, step by step. Nothing goes
outside your own folders, and nothing asks for `sudo` or an administrator.

1. **Windows.** In PowerShell:

   ```
   $env:COMTRADER_YES = 1
   irm https://raw.githubusercontent.com/renzo70/Comtrader/master/install.ps1 | iex
   ```

   It builds with the g++ and CMake this computer has. When it has none,
   it downloads WinLibs (g++ with CMake and Ninja), checks the zip against
   the SHA-256 written in the script, builds, and deletes it. The command
   goes to `%LOCALAPPDATA%\Programs\comtrader\bin`, added to your PATH.

2. **Linux and macOS**, when `c++ --version` and `cmake --version` answer
   (g++ 11 or clang 14, or newer; CMake 3.17 or newer):

   ```
   curl -fsSL https://raw.githubusercontent.com/renzo70/Comtrader/master/install.sh | sh
   ```

   The command goes to `~/.local/bin`.

3. **Linux without a compiler, and without `sudo`.** Conda-forge has g++ and
   CMake, and micromamba (one program, from GitHub) installs them in your
   home:

   ```
   mkdir -p ~/.local/opt && cd ~/.local/opt
   curl -fsSL -o micromamba https://github.com/mamba-org/micromamba-releases/releases/latest/download/micromamba-linux-64
   chmod +x micromamba
   ./micromamba create -y -r ~/.local/opt/mamba -p ~/.local/opt/cxx -c conda-forge gxx cmake make
   PATH=~/.local/opt/cxx/bin:$PATH LDFLAGS="-static-libstdc++ -static-libgcc" \
     sh -c 'curl -fsSL https://raw.githubusercontent.com/renzo70/Comtrader/master/install.sh | sh'
   ```

   (`micromamba-linux-aarch64` on an ARM computer.) With those `LDFLAGS`
   the command does not need `~/.local/opt` once built: it can go.

4. **macOS without a compiler.** The compiler is Apple's, in its Command
   Line Tools: `xcode-select --install`. This is the one step that can ask
   for an administrator; most Macs that have built anything have them
   already. CMake needs none: micromamba installs it as in 3
   (`micromamba-osx-arm64`, or `micromamba-osx-64` on Intel; `cmake` alone).

5. **Then** `comtrader help` answers, and `comtrader help COMMAND` tells
   each command. `--test` (`-Test` on Windows) runs the tests before
   installing. Every command that reports takes `--json`, for an agent to
   read.

### Linux

First the compiler and CMake (g++ 11 or clang 14, or newer; CMake 3.17 or
newer):

```
sudo apt install g++ cmake curl        # Debian, Ubuntu
sudo dnf install gcc-c++ cmake         # Fedora
sudo pacman -S --needed gcc cmake      # Arch
```

Then:

```
curl -fsSL https://raw.githubusercontent.com/renzo70/Comtrader/master/install.sh | sh
```

The command goes to `~/.local/bin/comtrader` and its manual to
`~/.local/share/man`: `man comtrader`. If `~/.local/bin` is not in your
PATH, the script says what to add.

### macOS

First Apple's compiler and CMake:

```
xcode-select --install
brew install cmake        # with Homebrew (https://brew.sh); or the installer at cmake.org
```

Then the same line as on Linux:

```
curl -fsSL https://raw.githubusercontent.com/renzo70/Comtrader/master/install.sh | sh
```

The command goes to `~/.local/bin/comtrader`, and `man comtrader` is its
manual.

### Windows

In PowerShell:

```
irm https://raw.githubusercontent.com/renzo70/Comtrader/master/install.ps1 | iex
```

It needs g++ (MinGW-w64) and CMake. When this computer has none, the script
offers to download one that needs no installing and no administrator rights:
[WinLibs](https://winlibs.com)' g++ with CMake and Ninja, a 274 MB zip,
checked against the SHA-256 written in the script. It is unpacked where the
build runs and deleted after it: the program built does not need it.
To answer yes before it asks (an agent, say), set `$env:COMTRADER_YES = 1`
first. If you use [MSYS2](https://www.msys2.org), the script takes its g++
instead: install it in the UCRT64 terminal with
`pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja`
and put `C:\msys64\ucrt64\bin` in your PATH.
The command goes to `%LOCALAPPDATA%\Programs\comtrader\bin\comtrader.exe`,
which the script adds to your PATH: open a new terminal to use it.

### From a copy of the repository

```
git clone https://github.com/renzo70/Comtrader
cd Comtrader
sh install.sh                                          # Linux, macOS
powershell -ExecutionPolicy Bypass -File install.ps1   # Windows
```

This builds that copy. `--test` (`-Test` on Windows) runs the tests before
installing, and `COMTRADER_PREFIX=DIR` (`$env:COMTRADER_PREFIX` on
Windows) installs in `DIR/bin`. Or build it by hand, as below.

## Build

Comtrader builds and runs on Linux, macOS and Windows, and the same tests
pass on the three on each push. On Linux and Windows it gives the same
results: the same measurements, and the same COMTRADE files byte
for byte. It needs a C++20 compiler and CMake. Nothing else. The fonts
are built into the program, so a figure looks the same on every system.
`cmake --install build --prefix DIR` puts the command in `DIR/bin`.

### Linux

Debian or Ubuntu:

```
sudo apt install build-essential cmake
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

On Fedora the packages are `gcc-c++ cmake`; on Arch, `gcc cmake`.
The program is `build/comtrader`.

### macOS

```
xcode-select --install
brew install cmake
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The program is `build/comtrader`.

### Windows

With [MSYS2](https://www.msys2.org), in its UCRT64 terminal:

```
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The program is `build/comtrader.exe`. The examples' `run.sh` scripts run
in that same terminal.

### The page

`comtrader view` carries its page inside the program, taken from
`web/dist/comtrader.html` when the program is built. Making that page again
needs [Emscripten](https://emscripten.org) (and node, which comes with it):

```
emcmake cmake -S . -B build-wasm -DCMAKE_BUILD_TYPE=Release
cmake --build build-wasm            # web/dist/comtrader.html, and the demonstrator: build-wasm/demo/index.html
cmake --build build                 # the program, with the new page
```

The page holds the calculations of `calcs/` as the program does (see
*Calculations of your own*): give `emcmake cmake` the same `-DCOMTRADER_CALCS`
if there are more elsewhere.

`ctest` in `build-wasm` checks the engine against the native program, and
drives the page in a Firefox with no window. `view` serves the page on
Windows too; `capture` and `view --live` are not on Windows (a live run's
ring is POSIX shared memory); `view --bus` reads a file or the standard
input, and has no such limit.

## Use

A channel is named by its record and its name, `r.VA`; in a list, the
record carries over (`r.VA,VB,VC`). `r.IAW+IAX` is the sum of two channels,
wherever a channel is read: the line current of a bay with two breakers,
whose two CTs are recorded apart (`--i r.IAW+IAX,IBW+IBX,ICW+ICX`).

A first look needs no project: the file itself.

```
comtrader look relay.cfg              # relay.look.png, and relay.look.fault.png: the fault, closer
comtrader look relay.cfg -o relay.pdf # the same, vector: relay.pdf and relay.fault.pdf
comtrader soe relay.cfg --summary     # every digital that changes, in order
comtrader analyze relay.cfg           # the fault: its type, onset, clearing, trip, phasors, loop
comtrader report relay.cfg            # relay.report.pdf: what analyze concludes, over the waveforms
```

Whether a COMTRADE file is what its revision of C37.111 says (1991, 1999,
2013): `check` reads the `.cfg` by the letter and the `.dat` against what the
`.cfg` declares, and says what is off, where, and under which clause.

```
comtrader check relay.cfg             # each thing off: error, warning or note; its file, line and clause
comtrader check *.cfg --json          # a folder of records, for a program
```

```
relay.cfg: C37.111-1999, ASCII, 2 analog and 2 status channels, 5 samples
  error   relay.cfg:4  [5.3.3]  analog channel 2 (IA) has no unit: it is one character at least
  warning relay.cfg:10  [5.3.7]  the seconds of the first sample have 3 decimals, six in 1999
  error   relay.dat  [5.3.6]  the .dat holds 5 samples, and the .cfg counts 6
does not conform: 2 errors, 1 warning, 0 notes
(in brackets, the clause of C37.111-1999, which is IEC 60255-24:2001)
```

It ends with 0 when every record conforms, 1 when one does not, 2 when one
cannot be read. An error is the standard not met; a warning, something read
as meant but not written as the standard writes it; a note, something
allowed and worth knowing (a name given to two channels, values marked
missing). It is the file that is checked, not the signals: a phase turned
or a ratio wrong is `analyze`'s to tell. A record that is off and that
`open` reads all the same is written again as a conforming one by
`export --comtrade`; the file given is never changed.

```
comtrader view relay.cfg              # the record in the browser: zoom, cursors, values
comtrader view                        # in a project: its records, followed as the project changes
comtrader view --live energ500        # a real-time run on this computer, as it goes
comtrader view --live gfl --spec fig.json   # laid out as the figure plot --spec draws, followed as it is edited
comtrader view --bus bus.pcap         # a process bus as it goes: the Sampled Values in a capture that grows
tcpdump -i eth0 -U -w - 'ether proto 0x88ba' | comtrader view --bus -   # or as the capturing program gives them
sudo comtrader view --bus eth0        # or heard on the interface itself (Linux)
```

The page lays its axes out by itself: a three-phase set an axis, the other
channels by unit. To arrange them, **Axes**, over the channels, makes of the
list a table: a row for each signal, a column for each axis (numbered from
the top, as the plot numbers them meanwhile) and a last one, `+`, for a new
axis. A box put on draws the signal on that axis, and a signal may be on
several; put off, it is taken off that one, and off its last one it is
hidden. What is arranged stays on a tab of its own, so the
first tab keeps all that was recorded. **Save layout** writes what is shown
as a figure's spec, the JSON that `plot --spec` draws:

```
comtrader plot --spec "Tab_1.json" -o fig.pdf      # the same axes, on paper
comtrader view --spec "Tab_1.json"                 # or the page laid out so again (or the file dropped on it)
```

The page never writes the project: the layout is a file of yours.

```
comtrader capture --live pwm --on conv.GHA --pre 0.001 --post 0.002   # when the gate switches
comtrader capture --live gfl --on Lf.a.i --above 2000 --follow --json            # every rise above 2 kA, a line each
```

It takes 0.1 s before the trigger and 0.3 s after unless told
(`--pre`, `--post`). A capture is a record of the project like any other (`pwm@0_004810`:
the run's name and the trigger's time), with its line in history and
`analyze` read from it; every command reads it. Where the names of the
channels do not tell the phases, `--v VA,VB,VC --i IA,IB,IC` say which to
analyze, given again for another place (the two ends of a line).

What is measured on a cycle (a phasor, an impedance, the fault) needs the
system's frequency. Where the record does not declare it, as a simulation's
often does not, it is measured on the signals of that place, 50 or 60 Hz, and the
result says on which: `50 Hz (measured on B2.a.v)`. A record may hold two
systems, as the two sides of a dc link. What is not clear is asked for
(`--freq`), not guessed.

`analyze` prints in the terminal. With `--save` the analysis is also kept in
the project, and a page open on it (`view`) shows it: what it found, marked on
the waveforms, and the same text. `--web` does that and opens the page.

`view` serves a page to this computer only (it prints the address; from
another one, through `ssh -L`). The page never changes the project: what
a cursor finds is measured afterwards with a command, which the page
offers ready to copy. The same page, `web/dist/comtrader.html`, opens from
the disk without the command: drop a `.cfg` with its `.dat`, a `.cff`, a
`.pl4`, a `.cev`, a PSCAD `.inf` with its `.out` files, PowerFactory's export, a CSV or a `.mat` on it. Wheel: zoom about the pointer. Drag: move.
Shift-drag: zoom to a stretch of time, or to a box (the time of every panel,
the height of the one it is drawn in). On a panel's vertical axis, the
wheel and a drag change its scale, a double click gives it back.
Click: cursor A; shift-click: cursor B; the arrows move A sample by
sample. `f`: the whole record. A converter's gate signals are drawn by leg, as its duty, and
as its switching when the window is short enough to see it.

*RMS* adds, under each panel of voltages or of currents, the RMS of the last
cycle at each instant (what `"transform": "rms"` draws in a figure): how a
magnitude rises and falls, without the wave. *Phasors* adds the magnitude and
the angle of each channel's phasor, cycle by cycle, and *Sequences* the
positive, negative and zero sequence of each three-phase set (named as its
channels, with 1, 2 or 0 where they differ: `VA`, `VB`, `VC` give `V1`, `V2`,
`V0`): what `phasor --series` measures, sample by sample. The angles are from
the first voltage shown, and there is none where there is nothing to measure.
All three need the record's frequency.

With `--live` the page is a scope on a run that is going on: the last
stretch of it, moving, and with *RMS*, *Phasors* and *Sequences* what they
measure as the samples come: the run sends its waveforms, and what is measured
of them is worked out here, on the computer that looks at them. With
*Table* open, each channel shown has the phasor of its last cycle, RMS and
angle from the first voltage, as `phasor --at` measures it, five times a second. Space freezes it, and the frozen stretch is a record
like any other (the fault found, cursors, phasors); *Save…* takes it out as
one COMTRADE file; space again follows the run from where it is.

With `--bus` the run is a stream of Sampled Values (IEC 61850-9-2) on a
process bus, seen while it passes. Comtrader only listens, and sends
nothing. On Linux it hears an interface itself, `--bus eth0`: a packet
socket opened to receive, which the kernel gives the Sampled Values and the
GOOSE alone, each frame with the time it came; the interface is promiscuous
for as long as it listens. That takes the capability CAP_NET_RAW: `sudo`,
or once `sudo setcap cap_net_raw+ep` on the program's file; it is let go as
soon as the socket is open. Anywhere, a program that captures can listen in
its place (tcpdump, or the dumpcap that comes with Wireshark, which on
Windows brings the capture driver), and Comtrader follows what it writes,
a `.pcap` or `.pcapng` that grows or its output on the standard input:

```
tcpdump -i eth0 -U -w - 'ether proto 0x88ba or ether proto 0x88b8' | comtrader view --bus -
dumpcap -i eth0 -f "ether proto 0x88ba" -w bus.pcapng     # in one terminal
comtrader view --bus bus.pcapng                            # in another
```

The computer has to see the frames: they are layer-2 multicast, so it sits
in the bus's VLAN or on a mirror port of the switch. One stream is followed,
the first that comes or the one `--sv ID` names; the others are named in the
page. Its channels and its time are those of the capture opened (below): a
sample goes where its smpCnt says, a lost one is NaN, the hour is smpCnt's
when the stream is synchronized. The rate is smpRate, or shows when smpCnt
first wraps (up to a second). Frozen, the stretch is a record with the
stream's `meta.sv`, measured like the capture opened with `comtrader open`.
A file is followed for as long as the page listens, and one begun again is
another run; the end of the standard input is the run's. A name that is an
interface and no file is the interface.

The GOOSE heard beside the stream are its digitals: a row for each boolean
of each control block (`goID.1`, `goID.4`), from its first message on. A
change is drawn where its message says it was made (the publisher's `t`),
between two samples, not where it arrived; what is said again with the
state number it had is no change. The page names each control block, and
says so when its messages are simulated, or when none has come for more
than twice its time allowed to live. Frozen, the record has them with its
samples (`digital.json`, `meta.goose`), and `analyze` sets them against the
fault. A bus with GOOSE and no Sampled Values is not shown live: open its
capture. The quality flags are not shown live yet either. A channel invalid
in every sample stays, empty.

`analyze` reads the fault from the three voltages and the three currents it
finds by their names (`--v`, `--i` say which, if there are several sets):

```
$ comtrader analyze examples/2-two-records/sel421_ab_1705.cfg
sel421_ab_1705   50 Hz, sampled at 2000 Hz   voltages VAY VBY VCY
            currents IAW IBW ICW
  fault     AB (phases a-b), told from the currents
            I2/dI1 = 0.66 at 29 deg (V2/dV1 at 64 deg), I0/dI1 = 0.00
  onset     0.0800 s, first in IAW
  cleared   0.3880 s: 308.0 ms, 15.4 cycles
            the currents stop at IAW 0.3880, IBW 0.3850, ICW 0.3900
  trip      TRIP at 0.2995 s: 219.5 ms after the onset,
            88.5 ms before the clearing
  ...
  loop ab   Z = 6.411 ohm at 70.3 deg (R = 2.164, X = 6.035), primary,
            the cycle to 0.1400 s
```

Under them, the phasors and the sequence components before, in and after
the fault, the largest currents and the lowest voltages.

Each phasor says how much of its cycle is not a sine: what a fit of a
level, a ramp and the sine leaves. A clean cycle leaves under 1 %. A
cycle with a fault's start or a pole opening, a fast offset, noise or a
saturating CT leaves more. Over 10 %, `analyze` and `phasor --at` warn
that the phasor is approximate. In the a-b record above, phase c's
current in the fault leaves 16 %: the cycles there are still bent, and
from 0.17 s on they are clean. `--json` gives it as `residual_pct`.

`--json` gives the
same as data, with the loop's path on the R-X plane; `--z1 MAG,DEG --z0
MAG,DEG` (or `--k0`) give a ground loop the line's compensation; `--save`
keeps the result as a finding of the project.

On a double-circuit line, `--parallel IN2 --z0m MAG,DEG` (or `--k0m`) puts
the other circuit's residual current in the ground loop, as a relay's
mutual compensation does (`impedance` takes them too). When another set of
currents in the record shows the same fault, `analyze` says what it sees
there, and warns if those currents are interrupted and the ones analyzed
are not: the fault may be on that circuit.

An analysis keeps its records, their alignment and what was found in a
project (`.comtrader/`), which the first `open` makes:

```
comtrader open relay.cfg --as r       # or relay.cff, relay.cev, run.pl4, Run.inf, scope.csv, results.txt, sim.mat, bus.pcap, a store
comtrader channels r
comtrader look r                      # the same first look, and its spec to start a figure from
comtrader select r -a VA,VB,VC,IA,IB,IC -d TRIP
comtrader phasor r.VA --at 0.1 --harmonic 2
comtrader sequence --abc r.VA,VB,VC --at 0.1
comtrader impedance --loop ab --v r.VA,VB,VC --i r.IA,IB,IC --at 0.1
comtrader impedance --loop ab --mho 76 --secondary --v r.VA,VB,VC --i r.IA,IB,IC
comtrader align --by onset --ch r.IN,s.IN   # two ends, two clocks: the fault sets t = 0
comtrader locate --loop cg --v r.VA,VB,VC --i r.IA,IB,IC --z1 47.6,84 --z0 113,77 \
    --length 97 --at 0.045 --remote-v s.VA,VB,VC --remote-i s.IA,IB,IC
comtrader soe r --summary
comtrader compare r s --rtol 1e-6        # two records of one case, sample by sample, with a verdict
comtrader export --comtrade out/r --rev 2013   # or --cff out/r.cff
comtrader plot --spec fig.json -o fig.pdf
comtrader plot run.B2.v -o fig.pdf --rate 20k   # points per second; auto (what the page can show), full (every sample)
```

A COMTRADE sampled at several rates opens as a record of each rate, `r`,
`r~2`, `r~3`..., the samples as recorded; `align --by abs-time` puts them
in their places. `Record::open(file, dir, rate)` reads one of them.

A CSV is read as an oscilloscope, a logger, a spreadsheet or a script saves
it: the separator (comma, semicolon, tab, spaces) and a decimal comma are
found, lines of text above the table are passed over, the names come from
the row over the numbers, with a unit in brackets (`IA (A)`, `VA [kV]`) or
from a row of units under them, and a column named time (`t`, `Time [ms]`,
`timestamp`) in s, ms, us or as dates and times gives the rate. It must be
one rate: a gap or a jump is refused, saying at which sample. A column of
0 and 1 only is a digital channel. A `.mat` (MATLAB 4 to 7, from MATLAB,
Simulink, Octave or SciPy) gives its vectors as channels, a matrix one of
each column, a structure field by field and Simulink's "structure with
time" signal by signal; the vector `t`, `time` or `tout` is the time, or a
number `fs` the rate, `dt` the step, and `f0` the system frequency.
`open` says what it passed over (another length, complex numbers, a MATLAB
object). With no time in the file, `--rate HZ` gives it. A MATLAB 7.3 file
is HDF5, another format: saved with `-v7` it opens. A PSCAD run opens by its
`.inf` (or any of its `.out` files): each `PGB` line names a channel by its
`Desc` and gives its `Units`, and the `.out` files beside it (`Run_01.out`,
`Run_02.out`...) hold the time and the channels in that order; a `Desc` used
in two groups takes its group (`Ia_BRK1`), and a `:` becomes `_`.
PowerFactory's export of its results (`.csv`, or `.txt` with tabs) is known
by its header: a row of objects (`Grid\Bus 1.ElmTerm`) over a row of
variables (`b:tnow in s`, `m:u:A in kV`). A channel is named by both,
`Bus 1.u_A`. An RMS or EMT run with a variable step is put on its most used
step, linearly between the simulation's points (a digital holds its state),
and `open` says how many samples were off it; when fewer than half of the
steps are that one, it asks for the results at a constant step. None of
these formats says the system frequency unless the file does: the commands
measure it, as for a `.pl4`. `export --comtrade` turns any of them into
COMTRADE.

A capture of a process bus (`.pcap` or `.pcapng`, as Wireshark or tcpdump
save it) opens as a record of each Sampled Values stream (IEC 61850-9-2),
named by the alias, then `ALIAS~2`, `ALIAS~3`..., and one record of its GOOSE
(IEC 61850-8-1), `ALIAS~goose`. A stream is known by its svID, APPID and
source; behind VLAN tags too. A stream of eight values is the PhsMeas1 of
IEC 61869-9: IA IB IC IN in A (sent in mA) and VA VB VC VN in V (sent in
cV); another is read as counts, S1, S2... The rate is smpRate, or where
smpCnt wraps, or the capture's times. Each sample goes where its smpCnt
says: a lost one is NaN, a repeated one is dropped. With smpSynch set, the
first sample's time is the top of the second smpCnt counts from; without,
the capture's. A value whose quality is invalid is NaN; questionable, test
and substituted become digitals (`IA.q.test`) when they ever happen; a
channel invalid throughout is passed over and said. The quality's bits are
read in either order, as the 2020 amendment or the 9-2LE guideline numbers
them. Each GOOSE boolean is a digital (`goID.1`, `goID.3.2` inside a
structure) that changes at the publisher's time `t`, not at the frame's
arrival; the other types (a double point, a number) are passed over and
named. The meta.json of each record keeps what was found: the variant
(`F4800S2I4U4`), samples lost, repeated and out of order, smpSynch as it
went, the latency (arrival less the sample's time), and for GOOSE the
messages, changes of state and lapses past twice the time allowed to live.

`comtrader help` lists every command, `comtrader help analyze` (or
`comtrader analyze --help`) tells one, and `man comtrader` is the manual
(installed with the command, except on Windows). The plot spec (a JSON file) places the
axes, scales a channel to per unit, sets tick spacing, plots one column
against another or as a distribution, and marks positions along the x axis.
[DESIGN.md](DESIGN.md) describes the formats and the conventions.

### A record with more than one sampling rate

A simulation that solves the parts of a circuit at different steps writes one
record, with a clock for each step and each signal on its clock. `open`,
`info` and `channels` tell the clocks:

```
comtrader open run.store --as m
opened m: 10 analog, 1 digital, 2 clocks: net 2001 samples @ 10000 Hz, fast 20001 samples @ 100000 Hz
```

Every signal is read at its own rate, and all are on the record's one time.
What measures each channel at an instant (`phasor`, `sequence`, `power`,
`locate`, `table`) takes channels of different clocks; `plot` and `look` draw
them together, and the page shows each trace with the samples of its clock.
What takes its channels sample for sample (`impedance`, a series of
sequences, `analyze`, `samples`, a calculation) asks for channels of one
clock, and says which clock each is on when they are not. `resample` carries
a signal to another clock of its record, so that they can be taken together:

```
comtrader resample m.INV.i --to net          # to a slower clock: the sample on each of its instants
comtrader resample m.P.v --to fast           # to a faster one: each sample held through its step
comtrader resample m.P.a.v --to fast --linear --as PaL     # or a line between two samples
comtrader impedance --loop ag --v m.P.v --i m.INV.a.i_net,INV.b.i_net,INV.c.i_net --at 0.08
```

Nothing is carried unasked, because how it is done changes what is measured:
a sample held is, on the whole, late by nearly half its step (0.81 degrees at
50 Hz, from 10 kHz to 100 kHz), and a line between samples is not what the
simulation saw.

A COMTRADE file and a CSV hold one rate, so `export` writes one for each
clock, with the clock's name: `export m --comtrade out` writes `out.net.cfg`
and `out.fast.cfg` with their `.dat`, `--cff run.cff` writes `run.net.cff`
and `run.fast.cff`, `--csv DIR` writes `analog.net.csv` and
`analog.fast.csv`. The digitals go with the fastest clock, where the instant
of a change is rounded least. A COMTRADE file with several rates is another
thing, the same channels at one rate and then at another: it is opened as a
record for each stretch.

### Calculations of your own

What Comtrader does not measure, you add: a calculation is a C++ file that
takes channels and gives signals, a sample at a time. Put it in `calcs/` and
build; there is no language of expressions to learn, and nothing of the
viewer or of the commands to touch. `calcs/unbalance.cpp` is a whole one (the
negative sequence of a three-phase set over its positive, in percent), and
the one to begin another from:

```cpp
#include "calc/Calc.hpp"

namespace {
struct Unbalance : comtrader::Calc {
    comtrader::Phasor a, b, c;       // what Comtrader measures, for you to use

    comtrader::Info describe() const override {
        return {"unbalance", "Negative over positive sequence of a three-phase set",
                {"a", "b", "c"}, {{"ratio", "%"}}};
    }
    void start(const comtrader::Setup& s) override { a.start(s); b.start(s); c.start(s); }
    void step(const double* in, double* out) override {   // one sample in, one out
        const std::complex<double> A = a.push(in[0]), B = b.push(in[1]), C = c.push(in[2]);
        const std::complex<double> turn = std::polar(1.0, 2.0 * comtrader::pi / 3.0);
        const double positive = std::abs(A + turn * B + turn * turn * C);
        const double negative = std::abs(A + turn * turn * B + turn * C);
        if (positive > 0.0) out[0] = 100.0 * negative / positive;
    }
};
}
COMTRADER_CALC(Unbalance)
```

`Comtrader/calc/Calc.hpp` is the whole interface, and tells the rest. A
calculation keeps in itself what it must remember from one sample to the
next; it reads no file and starts no thread.

With the program built (`cmake --build build`, a C++ compiler and nothing
else), the command line has it, and its name is a command:

```
comtrader calc --list                               # those this comtrader was built with
comtrader unbalance r.VA,VB,VC --at 0.15            # its outputs at an instant (--json)
comtrader unbalance r.VA,VB,VC --series --as UNB    # kept as a signal of the record: table, plot, report
```

So a calculation is tried on a record, with numbers, before any page is
made. The build stops if its name is a command's or is not well formed
(`comtrader calc --check`).

With the page built too (see *The page*), it has a box by the calculation's
name beside *RMS*, *Phasors* and *Sequences*, which draws its outputs under
the voltages and the currents, of a record and of a run as it goes: one that
takes one channel, of each channel shown; one that takes three, of each
three-phase set. It is the same source built twice, so the page gives what
the command gives.

Calculations that are not to be in the repository go in a folder of their
own, given when the build is configured (several folders: `;` between them):

```
cmake -S . -B build -DCOMTRADER_CALCS=/path/to/my/calcs
```

## How accurate

`ctest` checks it on every change. [tests/accuracy.cpp](tests/accuracy.cpp)
works out 95 faults on a 132 kV line by symmetrical components, so each
answer is known exactly. It writes them as COMTRADE records, hands them to
`comtrader analyze` and `comtrader locate` as a user would, and measures
every error. The cases cover:

- **every type:** the ten types of fault, near the relay, in the middle and
  at the far end, at 4800 Hz and 60 Hz;
- **no offset:** the same faults without their decaying offset;
- **1 to 10 kHz:** a-g, b-c and three-phase faults at eight sampling rates
  from 1000 to 10 000 Hz, at 50 and 60 Hz, with whole and broken numbers of
  samples per cycle;
- **noise:** white noise of 1 and 5 % of the load's current and of the
  voltage;
- **harmonics:** 5 % each of the 3rd, 5th and 7th in the currents;
- **fault resistance:** faults through 5 and 20 Ω with 600 A of load.

| worst error | every type | no offset | 1 to 10 kHz | noise | harmonics | fault resistance |
|---|---|---|---|---|---|---|
| type | all right | all right | all right | all right | all right | all right |
| onset (late by) | 0.74 ms | 0.12 ms | 0.74 ms | 1.78 ms | 0.12 ms | 0.12 ms |
| clearing | -0.21 ms | -0.21 ms | -0.52 ms | -0.01 ms | -0.23 ms | 0.00 ms |
| loop impedance | -0.53 % | 0.00 % | -0.61 % | -1.96 % | -0.41 % | -0.37 % |
| loop angle | 0.29 deg | 0.00 deg | 0.31 deg | -0.55 deg | 0.25 deg | 0.26 deg |
| current in the fault | 0.51 % | 0.00 % | 0.58 % | 0.28 % | 0.40 % | 0.35 % |
| voltage in the fault | 0.00 % | 0.00 % | 0.00 % | 2.86 % | 0.00 % | 0.00 % |
| reactance | 0.33 % of line | 0.00 % of line | 0.38 % of line | -1.55 % of line | 0.18 % of line | -6.00 % of line |
| Takagi | 0.32 % of line | 0.00 % of line | 0.33 % of line | -1.60 % of line | 0.16 % of line | 0.62 % of line |
| not a sine, in the fault | 0.22 % | 0.00 % | 0.23 % | 15.10 % | 8.72 % | 0.22 % |

How to read the table:

- **Onset:** a fault's current starts from the load's without a step, so its
  start shows a little later.
- **Clearing:** within two samples.
- **The rest, with no noise:** the error is what the decaying offset leaves
  after the four averaged cycles.
- **Reactance with fault resistance:** −6 % at 20 Ω is the method's own
  error, which Takagi's corrects. It is not a measurement error.
- **Not a sine:** the most of a fault's cycle that is not a sine (see
  `analyze` above). Clean faults leave 0.2 %. Three harmonics of 5 % each
  leave 8.7 %, under the 10 % warning. Noise of 5 % passes it, and is
  warned of.

The test fails when a figure passes its bound:

- 1 ms for the onset and 2 samples for the clearing;
- 1 % for the impedance, the current and the voltage;
- 0.5° for the loop angle;
- 0.5 % of the line for the location;
- 5 % for what is not a sine, in clean faults;
- 1 % for Takagi with fault resistance;
- with noise: 2 ms for the onset, 3 % for the impedance, the current and the
  voltage, 1° for the loop angle, and 2 % of the line for the location.

## As a library

Two libraries, one on the other, neither with a command line, a project or
any drawing:

- **libcomtrade** is COMTRADE alone: C37.111 (1991, 1999, 2013) read and
  written, a whole record at once or a sample at a time, as a recorder
  writes it. A maker who needs its equipment to write COMTRADE links this
  one and nothing else.
- **libcomtrader** opens a record, in COMTRADE or another format (`.cev`,
  `.pl4`, PSCAD, PowerFactory, CSV, `.mat`), and measures it: phasors, the fault analysis, the
  envelopes.

A recorder, writing as it samples:

```cpp
#include "io/ComtradeStream.hpp"

io::StreamHeader h;
h.station = "BAY 1";
h.device = "REC-01";
h.dat_format = "int16";
h.line_frequency = 60;
h.sample_rate = 4800;
h.first_sample = "15/07/2024,10:00:00.000000";
h.analog = {{"VA", "kV"}, {"IA", "A"}};
h.analog[0].min = -150;   h.analog[0].max = 150;    // the converter's full scale
h.analog[1].min = -20000; h.analog[1].max = 20000;
h.digital = {{"TRIP"}};

io::ComtradeStream rec("fault", h);    // fault.dat, written as samples come
for (...) rec.sample({va, ia}, {trip});
rec.trigger(n);                        // sample n, also one already written
rec.close();                           // fault.cfg
```

The same record, opened and analyzed:

```cpp
#include "lib/Record.hpp"
#include "measure/Fault.hpp"

comtrader::Record r = comtrader::Record::open("relay.cfg");
const auto va = r.column("VA"), vb = r.column("VB"), vc = r.column("VC");
const auto ia = r.column("IA"), ib = r.column("IB"), ic = r.column("IC");
const measure::FaultAnalysis f = measure::analyzeFault(
    va.values, vb.values, vc.values, ia.values, ib.values, ic.values,
    r.sampleRate(), r.frequency());
// f.type ("AG", "BC", "ABC"), f.onset, f.clearing, f.before, f.during, f.after, f.z
```

Or the waveforms alone, from any of the formats, to play them through a
converter (a DAC, an amplifier of a test set):

```cpp
comtrader::Record r = comtrader::Record::open("sim.mat");   // .cfg, .cff, .cev, .pl4, .inf, .csv, .txt
for (const std::string& name : r.analog()) {
    const store::Column c = r.column(name);   // in physical units (c.unit), at c.sample_rate,
    // c.values[i] at c.start + i / c.sample_rate s: scaled to the converter's range and sent
}
```

To build another program on them, install them apart from the command:

```bash
cmake --install build --component library --prefix /opt/comtrader
```

and in that program's CMakeLists.txt:

```cmake
find_package(Comtrader REQUIRED)    # cmake -DCMAKE_PREFIX_PATH=/opt/comtrader
target_link_libraries(recorder PRIVATE Comtrader::comtrade)    # COMTRADE alone
target_link_libraries(analysis PRIVATE Comtrader::comtrader)   # and the analysis
```

[tests/recorder](tests/recorder) is such a program;
[tests/comtrade_stream.cpp](tests/comtrade_stream.cpp),
[tests/library_use.cpp](tests/library_use.cpp),
[tests/formats.cpp](tests/formats.cpp) and
[tests/fault_analysis.cpp](tests/fault_analysis.cpp) are the smallest uses.

## License

Copyright (C) 2026 Renzo Fabian <renzo.fe@ieee.org>. GNU General Public License, version 3
([LICENSE](LICENSE)). The fonts in `Comtrader/app/fonts` keep their own
licenses, given beside them.

Bugs: [issues](https://github.com/renzo70/Comtrader/issues). `comtrader
version` says which version and which commit a program was built from:
give it with a report.
