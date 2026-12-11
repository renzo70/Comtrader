# Comtrader

The workspace where a power-system transient is studied: the records of a
disturbance, whether a relay or a recorder wrote them or a simulation
produced them, brought into one project, measured, compared, concluded
on, and drawn.

**Every record, one model.** COMTRADE (IEEE C37.111, 1991, 1999 and 2013, also the 2013 single `.cff` file), the
SEL compressed event report (`.CEV`, with the relay's own summary,
quantities and settings), ATP `.pl4` files (binary and ASCII), and the
per-channel store written by the CTP transients program are read into one
canonical store, one file per
channel, in physical units. Everything else works on that store, whatever
the record came from.

**A study, not a viewer.** A project holds as many records as the event
needs: from both ends of a line, or a field record beside its simulation.
On them Comtrader measures what protection work asks for: phasors with
the full-cycle or the cosine filter, harmonics, sequence components,
power, apparent impedance of any loop and the distance a mho element
measures, peaks and RMS, digital timing
and the sequence of events. It also
compares two records sample by sample, with a verdict.

**Kept like a git repository.** `comtrader init` creates a `.comtrader/`
folder, each command records what it did in its history, and the records
themselves are never modified. Conclusions go to
`findings.jsonl`, each with its evidence and its source. A person returning
tomorrow, or an agent starting fresh, reads what was found and how.

**Made to be driven by a person or by a program.** Each command is one
short process: text for a person, `--json` for a program, errors on stderr,
exit codes. It composes with the shell (`jq`, `xargs`, globbing) as git
does.

**Written from the ground up, on two libraries.** Comtrader is plain
C++20 and its standard library, plus Cairo (through cairomm) and FreeType
to draw. Everything else is its own code, about 11,100 lines: the COMTRADE
reader and writer (also the 2013 single `.cff`), the `.CEV` and `.pl4` readers, the JSON it keeps its state in, the
phasor filters, sequence components, power and impedance, fault location, the alignment of records by the fault itself, the zip of a store, the
command line, and the whole plot: axes, ticks, legends, digital bars and
the band of events. There is no plotting library, no JSON library, no
numerical library and no Boost. Without Cairo everything but `plot`
still builds, on the standard library alone.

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

## Build

Comtrader builds and runs on Linux and on Windows, and gives the same
results on both: the same measurements, and the same COMTRADE files byte
for byte. It needs a C++20 compiler and CMake, and for plots two libraries:
Cairo (through its C++ binding, cairomm) and FreeType. Nothing else.
Without them everything but `plot` still builds. The fonts are
built into the program, so a figure looks the same on every system.

### Linux

Debian or Ubuntu:

```
sudo apt install build-essential cmake pkg-config libcairomm-1.16-dev libfreetype-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

On Fedora the packages are `gcc-c++ cmake cairomm1.16-devel freetype-devel`.
The program is `build/comtrader`.

### Windows

With [MSYS2](https://www.msys2.org), in its UCRT64 terminal:

```
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
    mingw-w64-ucrt-x86_64-cairomm-1.16 mingw-w64-ucrt-x86_64-freetype
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The program is `build/comtrader.exe`. The examples' `run.sh` scripts run
in that same terminal.

## Use

A channel is named by its record and its name, `r.VA`; in a list, the
record carries over (`r.VA,VB,VC`).

```
comtrader init
comtrader open relay.cfg --as r       # or relay.cff, relay.cev, run.pl4, a store
comtrader channels r
comtrader look r                      # a first look: every channel on a page, and its spec
comtrader select r -a VA,VB,VC,IA,IB,IC -d TRIP
comtrader phasor r.VA --at 0.1 --harmonic 2
comtrader sequence --abc r.VA,VB,VC --at 0.1
comtrader impedance --loop ab --v r.VA,VB,VC --i r.IA,IB,IC --at 0.1
comtrader impedance --loop ab --mho 76 --secondary --v r.VA,VB,VC --i r.IA,IB,IC
comtrader align --by onset --ch r.IN,s.IN   # two ends, two clocks: the fault sets t = 0
comtrader locate --loop cg --v r.VA,VB,VC --i r.IA,IB,IC --z1 47.6,84 --z0 113,77 \
    --length 97 --at 0.045 --remote-v s.VA,VB,VC --remote-i s.IA,IB,IC
comtrader soe r --summary
comtrader compare r s --rtol 1e-6
comtrader export --comtrade out/r --rev 2013   # or --cff out/r.cff
comtrader plot --spec fig.json -o fig.pdf
```

`comtrader help` lists every command. The plot spec (a JSON file) places the
axes, scales a channel to per unit, sets tick spacing, plots one column
against another or as a distribution, and marks positions along the x axis.
[DESIGN.md](DESIGN.md) describes the formats and the conventions.

## License

GNU General Public License, version 3 ([LICENSE](LICENSE)). The
fonts in `Comtrader/app/fonts` keep their own licenses, given beside them.
