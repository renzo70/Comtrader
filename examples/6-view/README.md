# The viewer

`comtrader view` shows the records in the browser: move the window, zoom,
set two cursors and read the values. The page carries Comtrader itself,
compiled to WebAssembly: what it measures, it measures with the same code
as the terminal. It only reads: it writes nothing in the project, and it
follows what the terminal does to it.

```
./run.sh        # the project and the pictures; uses ../../build/comtrader, or $COMTRADER
comtrader view  # then here: the page in your browser
```

The pictures are taken by [`shots.js`](shots.js) in a Firefox with no
window ([`../../tests/web/bidi.js`](../../tests/web/bidi.js) drives it, as
it does the viewer's test): they need node 22 or later and Firefox.

## Three ways in

```
comtrader view                          # in a project: its records
comtrader view relay.cfg                # a record's file, with no project: nothing is written
```

The third is the page itself, `web/dist/comtrader.html`, opened from the
disk: drop the files on it (`.cfg` with its `.dat`, `.cff`, `.cev`,
`.pl4`). Nothing leaves the computer in any of the three.

## What it shows

![](out/open.png)

The record of [`../1-comtrade`](../1-comtrade), in a project where the
analysis was kept:

```
$ comtrader open ../1-comtrade/sel421_ag_fault.cfg --as sel
$ comtrader analyze sel --save
...
  saved     finding f1
$ comtrader view
comtrader view: http://127.0.0.1:8765/?k=...
  the project .../6-view (1 record), read only; the page follows its changes
  Ctrl-C ends it
```

What `analyze` concluded goes on the left (the fault, its onset, the
clearing, the trip, the loop) and as dashed marks over the waves. The
page opens on the three voltages and the three currents of the fault and
the digitals that change; the rest are in the list on the left, to tick.
The names of the traces go right of their panel, and the digital rows
alternate two tones, so a bar is followed to its name.

The wheel zooms about the pointer, a drag moves the window, a double click
shows the whole record, and *Fault* shows the fault with its margin.

## Cursors and the table, from a link

![](out/cursors.png)

A link says what to show. The address `view` prints, with more after it:

```
http://127.0.0.1:8765/?k=...&fault=1&a=0.1525&b=0.1865
```

`fault=1` is the fault with its margin, `a` and `b` the two cursors (here
the cycle `analyze` measured the fault on, and the clearing); also `t0`
and `t1` (a window), `show` and `hide` (channels), `autoy=1`. A click sets
cursor A, a click with shift cursor B, the arrows move A a sample at a
time, and Escape takes them away.

*Table* gives, for each channel, the value at the pointer, at A, at B and
B − A, and the RMS and the angle of the cycle that ends at A, from the
first voltage. They are the numbers of the terminal:

```
$ comtrader phasor sel.VAY,IAW --at 0.1525
sel.IAW: 1734.8 A @ -159.04 deg (f=50)
sel.VAY: 63.335 kV @ -85.62 deg (f=50)
```

IAW leads by −159.04 − (−85.62) = −73.4°, the table's angle. *Copy the
command* gives that command, ready to paste.

## A record opened in the terminal, and a tab

![](out/tabs.png)

With the page open, the terminal opens another record (the 17:05 fault of
[`../2-two-records`](../2-two-records)) and keeps its analysis:

```
$ comtrader open ../2-two-records/sel421_ab_1705.cfg --as f1705
$ comtrader analyze f1705 --save
```

The page shows it without being loaded again, under the first, with its
own marks. Then `+` makes a tab, named on the tab itself (here
`currents`), and the channels ticked on it are what it keeps: the three
currents of each record, nothing else. `All` still shows everything;
going from one tab to the other keeps the window and the cursors. A
double click renames a tab and its × closes it. Tabs live in the page:
the project is not written.

## Files

| file | what it is |
|---|---|
| `run.sh` | the project, its analysis, and the pictures |
| `shots.js` | the pictures, taken in a Firefox with no window |
| `out/` | the three pictures |
