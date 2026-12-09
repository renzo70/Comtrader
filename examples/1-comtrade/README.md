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
sel.IAW: 436.642 A @ -99.9701 deg (f=50)
sel.VAY: 135.714 kV @ 57.5001 deg (f=50)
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

## The elements, in order

```
$ comtrader soe sel
0.0995  sel.32GF -> 1        forward ground direction
0.102   sel.TRIP -> 1        trip
0.102   sel.Z1G -> 1         zone 1, ground
0.192   sel.52AA1 -> 0       breaker pole a open
...                          (32GF and Z1G drop out and chatter once)
0.342   sel.TRIP -> 0
```

The trigger is the trip (0.102 s from the start of the record): in the
figure the time is counted from it, and the breaker's auxiliary contact
reports the pole open 90 ms later.

## Files

| file | what it is |
|---|---|
| `sel421_ag_fault.cfg`, `.dat` | the record (COMTRADE 1999, binary) |
| `fig.json` | the figure: axes, channels, colours |
| `run.sh` | every step, from `comtrader init` to the figure |
| `out/` | the figure, as PNG and PDF |
