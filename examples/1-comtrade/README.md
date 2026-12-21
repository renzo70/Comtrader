# A relay's own record: a phase-a-to-ground fault seen by a SEL-421

A COMTRADE 1999 record from a SEL-421 line relay: 50 Hz, 2 kHz, 14 analog
and 360 digital channels, 0.5 s around a phase-a-to-ground fault that the
relay cleared in zone 1. The record is real; its dates were set to
1 January 2000 and the relay's header file (with its settings and serial
number) is left out.

```
./run.sh        # uses ../../build/comtrader, or $COMTRADER
```

![](out/sel421_ag_fault.png)

## The relay's numbers, measured again

The relay reported, for this event, 437 A and 135.67 kV before the fault,
and 1732 A and 63.32 kV during it. Comtrader, from the samples alone:

```
$ comtrader phasor sel.IAW,VAY --at 0.06            # before the fault
sel.IAW: 436.64 A @ -99.97 deg (f=50)
sel.VAY: 135.71 kV @ 57.50 deg (f=50)
```

The current lags the voltage by 157.5°, as in the relay's report.

During the fault the current carries a decaying offset, so the relay
measures it with a cosine filter. The same filter, every quarter cycle from
the trigger on:

```
$ comtrader phasor --series sel.IAW,VAY --filter cosine --stride 0.25
$ comtrader table sel.IAW_mag,VAY_mag --window 0.1,0.16 --dt 0.005 --transpose
ms→trig  sel.IAW_mag [A]  sel.VAY_mag [kV]
   -2.3            586.1             116.7
    2.7            688.7             94.79
    7.7             1430             80.25
   12.7             1603             65.81
   17.7             1733             63.53
   22.7             1785             63.47
   27.7             1737             63.33
   32.7             1718             63.37
   37.7             1735             63.39
   42.7             1741             63.35
   47.7             1735             63.32
```

One cycle after the fault the filter settles at 1733–1741 A and 63.32–63.39 kV:
the relay's 1732 A and 63.32 kV.

## The sequence of events

Besides its 14 analog channels the record carries 360 digital ones: the
relay's Relay Word bits (its elements, logic and contacts), each 0 or 1 at
every sample. `soe` (sequence of events) lists their changes of state in
time order: the relay's own account of what it decided and when. Each
instant is given twice: in seconds from the start of the record (`t/s`,
what `--at` and `--window` take) and in ms from the trigger (`ms→trig`,
as the figure and `table` count it). It reads every digital channel of the
record; nothing has to be selected first.

`--summary` gives one line per channel that changes, in the order of its
first change, so none is missed: 50 of the 360 change, 109 times in all.

```
$ comtrader soe sel --summary
      t/s  ms→trig  first  changes  ends  channel
    0.097     -4.8  rise         2     0  sel.FIDEN
   0.0995     -2.3  rise         4     0  sel.32GF
    0.102      0.2  rise         2     0  sel.TPB1
...
    0.102      0.2  rise         2     0  sel.TRIP
...
    0.192     90.2  fall         1     0  sel.52AA1
...
   0.2245    122.7  rise         1     1  sel.3PO
   0.2245    122.7  rise         1     1  sel.LOPHC
   0.4245    322.7  rise         1     1  sel.SOTFE
50 channels change, 109 changes
```

`first` is which way the channel first changes, and `ends` its state at
the end of the record: a rise, 2 changes and ending at 0 is a pulse; 4
changes, a pulse that chattered.
From that list, twelve tell the story, and `--ch` gives every change of
those:

```
$ comtrader soe sel --ch FIDEN,FSA,32GF,Z1G,TRIP,OUT101,KEY,IN101,52AA1,52AB1,52AC1,3PO
      t/s  ms→trig  edge  channel
    0.097     -4.8  rise  sel.FIDEN
   0.0995     -2.3  rise  sel.32GF
    0.102      0.2  rise  sel.FSA
    0.102      0.2  rise  sel.KEY
    0.102      0.2  rise  sel.OUT101
    0.102      0.2  rise  sel.TRIP
    0.102      0.2  rise  sel.Z1G
    0.188     86.2  fall  sel.IN101
    0.192     90.2  fall  sel.52AA1
...
```

Read in order, by the time from the trip (the record's trigger), as the
figure gives it too:

| ms | channel | what it is |
|---:|---|---|
| −4.8 | FIDEN ↑ | fault identification logic picks up |
| −2.3 | 32GF ↑ | ground directional element: the fault is forward |
| 0.2 | Z1G ↑ | zone 1 ground distance element |
| 0.2 | FSA ↑ | the fault is identified as phase a to ground |
| 0.2 | TRIP ↑ | trip; the output contact OUT101 closes with it |
| 0.2 | KEY ↑ | permissive signal keyed to the remote end |
| 86.2 | IN101 ↓ | a control input, wired at the station, drops |
| 90.2 | 52A a, b, c ↓ | the breaker's auxiliary contacts: all three poles open |
| 122.7 | 3PO ↑ | the relay declares the three poles open |
| 240.2 | TRIP ↓ | the trip resets (after the window of the figure) |

From the trigger to the breaker open, 90 ms: 4.5 cycles. After the poles
open, 32GF, Z1G and KEY drop out, chatter once at 107.7 ms, and drop out
for good at 110.2 ms.

`soe --window a,b` keeps the events in a window, `--first` only the
first. `events` and `timing` take any digital channel the same way, and
so does the figure: it names its twelve in `fig.json`.

In the figure, each digital channel is a bar while it is 1. The line
above the bars is the same sequence of events: the channels marked in
`fig.json` (`"mark": "first"`, their first change in the window) with the
direction of the change and the time from the trigger in ms, and a dashed
line through every axis at each one.

## A report, and a figure for a paper

The same record gives a page to read the event from, and a figure to put
in a paper.

`report` needs no spec: on top what `analyze` concludes (the fault, its
onset, the trip, the clearing, the largest current, the lowest voltage,
the loop's impedance), then the voltages, the currents and the elements
named, on a US Letter page. Times are from the trigger, as the x axis
reads them; the window goes from 3 cycles before the onset to 3 after the
last change. It leaves its spec next to the page (`out/report.json`), to
change and draw again with `plot --spec`.

```
comtrader report sel --digitals FIDEN,32GF,Z1G,TRIP,KEY,52AA1,3PO -o out/report.pdf
```

![](out/report.png)

`fig_ieee.json` is one IEEE column, 3.5 in wide, from 40 ms before the
trigger to 160 ms after: no header (the caption says what it is), no
grid, the type at 6.5 pt so it reads at 1:1 in the column. The phases
in their colours, the cosine magnitude of Ia dashed, and seven elements,
each in its colour. The PDF is vector, its fonts embedded (17 KB):

<img src="out/sel421_ag_fault_ieee.png" width="380">

## Files

| file | what it is |
|---|---|
| `sel421_ag_fault.cfg`, `.dat` | the record (COMTRADE 1999, binary) |
| `fig.json` | the figure: axes, channels, colours, which changes are marked |
| `fig_ieee.json` | the figure for a paper: one IEEE column |
| `run.sh` | every step, from `comtrader init` to the figures |
| `out/` | the figures and the report, as PNG and PDF; `report.json`, the spec `report` wrote |
