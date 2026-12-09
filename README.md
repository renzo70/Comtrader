# Comtrader

A command-line workbench for power-system waveform records: COMTRADE files
(IEEE C37.111, 1999 and 2013), ATP `.pl4` files, and the per-channel store
written by the CTP transients program. It reads records, measures them,
compares them, and draws figures ready for a paper.

A Comtrader project is kept like a git repository: `comtrader init` creates
a `.comtrader/` folder, each command records what it did, and the samples
are never copied into the project.

## Build

C++20, CMake, and cairomm with FreeType for plots (without them, everything
but `plot` still builds).

```
cmake -S . -B build
cmake --build build
```

## Use

```
comtrader init
comtrader open relay.cfg --as r
comtrader channels r
comtrader phasor r:VA --at 0.1 --harmonic 2
comtrader sequence --abc r:VA,r:VB,r:VC --at 0.1
comtrader compare r s --rtol 1e-6
comtrader plot r:VA,VB,VC r:IA,IB,IC -o fig.pdf
comtrader plot --spec fig.json -o fig.pdf
```

`comtrader help` lists every command. The plot spec (a JSON file) places the
axes, scales a channel to per unit, sets tick spacing, plots one column
against another or as a distribution, and marks positions along the x axis.
[DESIGN.md](DESIGN.md) describes the formats and the conventions.

## License

GNU General Public License, version 3 ([LICENSE](LICENSE)). The
fonts in `Comtrader/app/fonts` keep their own licenses, given beside them.
